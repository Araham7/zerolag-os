/* libzl-display.c: zl-display protocol v0 ka app wala hissa (memfd buffers, SCM_RIGHTS). */
#define _GNU_SOURCE
#include "zl/display.h"
#include "display-protocol.h"

#include <errno.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

static int send_fd(int sock, const void *m, size_t n, int fd)
{
	struct iovec iov = { (void *)m, n };
	char cbuf[CMSG_SPACE(sizeof(int))] = {0};
	struct msghdr mh = { .msg_iov = &iov, .msg_iovlen = 1 };
	if (fd >= 0) {
		mh.msg_control = cbuf; mh.msg_controllen = sizeof cbuf;
		struct cmsghdr *cm = CMSG_FIRSTHDR(&mh);
		cm->cmsg_level = SOL_SOCKET; cm->cmsg_type = SCM_RIGHTS; cm->cmsg_len = CMSG_LEN(sizeof(int));
		memcpy(CMSG_DATA(cm), &fd, sizeof fd);
	}
	return sendmsg(sock, &mh, MSG_NOSIGNAL) == (ssize_t)n ? 0 : -1;
}

/* Ek khaas type ka jawab aane tak ruko (setup ke waqt hi, max 2 second). */
static int wait_for(int fd, uint32_t type, void *out, size_t n)
{
	for (;;) {
		struct pollfd p = { fd, POLLIN, 0 };
		if (poll(&p, 1, 2000) <= 0) { fprintf(stderr, "libzl-display: compositor jawab nahi de raha\n"); return -1; }
		uint8_t m[ZL_DP_MAX_MSG];
		ssize_t r = recv(fd, m, sizeof m, 0);
		if (r <= 0) return -1;
		const struct zl_dp_hdr *h = (const void *)m;
		if (h->type == ZL_DP_ERROR) { fprintf(stderr, "libzl-display: compositor ne mana kiya\n"); return -1; }
		if (h->type == type && (size_t)r == n) { memcpy(out, m, n); return 0; }
	}
}

int zl_display_connect(struct zl_display *d, const char *path)
{
	memset(d, 0, sizeof *d);
	if (!path) path = getenv("ZL_DISPLAY_SOCKET");
	if (!path) path = ZL_DP_SOCKET_DEFAULT;
	d->fd = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0);
	struct sockaddr_un a = { .sun_family = AF_UNIX };
	snprintf(a.sun_path, sizeof a.sun_path, "%s", path);
	if (d->fd < 0 || connect(d->fd, (struct sockaddr *)&a, sizeof a)) {
		fprintf(stderr, "libzl-display: %s: %s\n", path, strerror(errno));
		if (d->fd >= 0) close(d->fd);
		d->fd = -1; return -1;
	}
	struct zl_dp_hello h = { { ZL_DP_HELLO, sizeof h }, ZL_DP_VERSION };
	struct zl_dp_welcome w;
	if (send_fd(d->fd, &h, sizeof h, -1) || wait_for(d->fd, ZL_DP_WELCOME, &w, sizeof w)) return -1;
	d->screen_w = w.screen_w; d->screen_h = w.screen_h; d->period_ns = w.period_ns;
	return 0;
}

int zl_surface_create(struct zl_display *d, struct zl_surface *s, int x, int y, uint32_t w, uint32_t h)
{
	memset(s, 0, sizeof *s);
	s->x = x; s->y = y; s->w = w; s->h = h; s->stride = w * 4;
	struct zl_dp_surface_create q = { { ZL_DP_SURFACE_CREATE, sizeof q }, x, y, w, h };
	struct zl_dp_surface_created r;
	if (send_fd(d->fd, &q, sizeof q, -1) || wait_for(d->fd, ZL_DP_SURFACE_CREATED, &r, sizeof r)) return -1;
	s->id = r.surface;
	for (int b = 0; b < 2; b++) {
		s->buf[b].size = (size_t)s->stride * h;
		s->buf[b].fd = memfd_create("zl-surface", MFD_CLOEXEC);
		if (s->buf[b].fd < 0 || ftruncate(s->buf[b].fd, (off_t)s->buf[b].size)) return -1;
		s->buf[b].px = mmap(NULL, s->buf[b].size, PROT_READ | PROT_WRITE, MAP_SHARED, s->buf[b].fd, 0);
		if (s->buf[b].px == MAP_FAILED) return -1;
		struct zl_dp_buffer_attach a = { { ZL_DP_BUFFER_ATTACH, sizeof a }, s->id, (uint32_t)b,
		                                 s->stride, ZL_DP_FORMAT_XRGB8888 };
		if (send_fd(d->fd, &a, sizeof a, s->buf[b].fd)) return -1;
	}
	return 0;
}

uint32_t *zl_surface_buffer(struct zl_surface *s, int *idx)
{
	for (int b = 0; b < 2; b++) if (!s->buf[b].busy) { *idx = b; return s->buf[b].px; }
	return NULL;
}

int zl_surface_commit(struct zl_display *d, struct zl_surface *s, int idx,
                      int dx, int dy, uint32_t dw, uint32_t dh, uint64_t input_ts_ns)
{
	struct zl_dp_commit c = { { ZL_DP_COMMIT, sizeof c }, s->id, (uint32_t)idx, dx, dy, dw, dh, input_ts_ns };
	s->buf[idx].busy = 1;
	return send_fd(d->fd, &c, sizeof c, -1);
}

int zl_display_dispatch(struct zl_display *d, struct zl_surface *s, const struct zl_display_events *ev)
{
	for (;;) {
		uint8_t m[ZL_DP_MAX_MSG];
		ssize_t r = recv(d->fd, m, sizeof m, MSG_DONTWAIT);
		if (r == 0) return -1;
		if (r < 0) return (errno == EAGAIN || errno == EINTR) ? 0 : -1;
		const struct zl_dp_hdr *h = (const void *)m;
		if (h->type == ZL_DP_RELEASE && r == sizeof(struct zl_dp_release)) {
			const struct zl_dp_release *q = (const void *)m;
			if (s && q->surface == s->id && q->buffer < 2) s->buf[q->buffer].busy = 0;
		} else if (h->type == ZL_DP_FRAME_DONE && r == sizeof(struct zl_dp_frame_done)) {
			const struct zl_dp_frame_done *q = (const void *)m;
			if (s) { s->frames_done++; s->last_flip_ns = q->ts_flip_ns; }
			if (ev && ev->frame_done) ev->frame_done(ev->ctx, q->ts_flip_ns);
		} else if (h->type == ZL_DP_INPUT && r == sizeof(struct zl_dp_input)) {
			const struct zl_dp_input *q = (const void *)m;
			if (ev && ev->input) ev->input(ev->ctx, q->x, q->y, (int)q->down, q->ts_ns);
		}
	}
}

void zl_display_close(struct zl_display *d, struct zl_surface *s)
{
	if (s) for (int b = 0; b < 2; b++) {
		if (s->buf[b].px && s->buf[b].px != MAP_FAILED) munmap(s->buf[b].px, s->buf[b].size);
		if (s->buf[b].fd > 0) close(s->buf[b].fd);
	}
	if (d->fd >= 0) close(d->fd);
	d->fd = -1;
}
