/* display-server.c: zl-display protocol v0 ka compositor wala hissa. */
#define _GNU_SOURCE
#include "display-server.h"

#include "../protocol/display-protocol.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

static void send_msg(int fd, const void *m, size_t n)
{
	/* SEQPACKET: poora message ek saath jaata hai. App slow ho to message chhoot sakta hai,
	 * compositor kabhi app ke liye ruk nahi sakta (MSG_DONTWAIT). */
	if (send(fd, m, n, MSG_DONTWAIT | MSG_NOSIGNAL) < 0 && errno != EAGAIN)
		fprintf(stderr, "zl-display: send: %s\n", strerror(errno));
}

static void send_error(int fd, uint32_t code)
{
	struct zl_dp_error e = { { ZL_DP_ERROR, sizeof e }, code };
	send_msg(fd, &e, sizeof e);
}

int zl_server_open(struct zl_server *s, const char *path, struct zl_image *scene,
                   const struct zl_image *base, uint64_t period_ns, zl_damage_fn fn, void *ctx)
{
	memset(s, 0, sizeof *s);
	for (int i = 0; i < ZL_SRV_MAX_CLIENTS; i++) s->cl[i].fd = -1;
	s->scene = scene; s->base = base; s->period_ns = period_ns;
	s->damage = fn; s->damage_ctx = ctx; s->focus = -1; s->next_id = 1;
	snprintf(s->path, sizeof s->path, "%s", path ? path : ZL_DP_SOCKET_DEFAULT);

	char dir[108]; snprintf(dir, sizeof dir, "%s", s->path);
	char *slash = strrchr(dir, '/');
	if (slash && slash != dir) { *slash = 0; mkdir(dir, 0755); }
	unlink(s->path);

	s->listen_fd = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
	if (s->listen_fd < 0) { perror("zl-display: socket"); return -1; }
	struct sockaddr_un a = { .sun_family = AF_UNIX };
	snprintf(a.sun_path, sizeof a.sun_path, "%s", s->path);
	if (bind(s->listen_fd, (struct sockaddr *)&a, sizeof a) || listen(s->listen_fd, 8)) {
		fprintf(stderr, "zl-display: %s: %s\n", s->path, strerror(errno));
		close(s->listen_fd); s->listen_fd = -1; return -1;
	}
	printf("zl-display: %s pe apps ka intezaar\n", s->path);
	return 0;
}

int zl_server_pollfds(const struct zl_server *s, struct pollfd *pfd, int max)
{
	int n = 0;
	if (s->listen_fd >= 0 && n < max) pfd[n++] = (struct pollfd){ .fd = s->listen_fd, .events = POLLIN };
	for (int i = 0; i < ZL_SRV_MAX_CLIENTS && n < max; i++)
		if (s->cl[i].fd >= 0) pfd[n++] = (struct pollfd){ .fd = s->cl[i].fd, .events = POLLIN };
	return n;
}

int zl_server_has_surfaces(const struct zl_server *s)
{
	for (int i = 0; i < ZL_SRV_MAX_SURFACES; i++) if (s->sf[i].used && s->sf[i].cur >= 0) return 1;
	return 0;
}

/* Screen ke ek hisse ko dobara jodo: pehle background, phir har surface z-order mein
 * (pehle bani = neeche). Phir compositor ko batao. */
static void recompose(struct zl_server *s, int x, int y, int w, int h)
{
	struct zl_image *sc = s->scene;
	if (x < 0) { w += x; x = 0; }
	if (y < 0) { h += y; y = 0; }
	if (x + w > (int)sc->w) w = (int)sc->w - x;
	if (y + h > (int)sc->h) h = (int)sc->h - y;
	if (w <= 0 || h <= 0) return;
	for (int j = 0; j < h; j++)
		memcpy(sc->px + (uint64_t)(y + j) * sc->stride + x,
		       s->base->px + (uint64_t)(y + j) * s->base->stride + x, (size_t)w * 4);
	for (int i = 0; i < ZL_SRV_MAX_SURFACES; i++) {
		struct zl_srv_surface *f = &s->sf[i];
		if (!f->used || f->cur < 0) continue;
		int x0 = x > f->x ? x : f->x, y0 = y > f->y ? y : f->y;
		int x1 = x + w < f->x + (int)f->w ? x + w : f->x + (int)f->w;
		int y1 = y + h < f->y + (int)f->h ? y + h : f->y + (int)f->h;
		if (x1 <= x0 || y1 <= y0) continue;
		struct zl_srv_buffer *b = &f->buf[f->cur];
		for (int yy = y0; yy < y1; yy++)
			memcpy(sc->px + (uint64_t)yy * sc->stride + x0,
			       b->px + (uint64_t)(yy - f->y) * b->stride + (x0 - f->x), (size_t)(x1 - x0) * 4);
	}
	s->damage(s->damage_ctx, x, y, w, h);
}

static void drop_surface(struct zl_server *s, int i)
{
	struct zl_srv_surface *f = &s->sf[i];
	int x = f->x, y = f->y, w = (int)f->w, h = (int)f->h, shown = f->cur >= 0;
	for (int b = 0; b < ZL_DP_MAX_BUFFERS; b++)
		if (f->buf[b].valid) munmap(f->buf[b].px, f->buf[b].size);
	memset(f, 0, sizeof *f);
	if (s->focus == i) s->focus = -1;
	if (shown) recompose(s, x, y, w, h);                 /* jahan surface thi wahan background */
}

static void drop_client(struct zl_server *s, int c)
{
	for (int i = 0; i < ZL_SRV_MAX_SURFACES; i++)
		if (s->sf[i].used && s->sf[i].client == c) drop_surface(s, i);
	close(s->cl[c].fd); s->cl[c].fd = -1; s->cl[c].hello = 0;
	printf("zl-display: app %d chala gaya\n", c);
}

static struct zl_srv_surface *find(struct zl_server *s, int c, uint32_t id)
{
	for (int i = 0; i < ZL_SRV_MAX_SURFACES; i++)
		if (s->sf[i].used && s->sf[i].client == c && s->sf[i].id == id) return &s->sf[i];
	return NULL;
}

static void handle_msg(struct zl_server *s, int c, const uint8_t *m, ssize_t n, int fd)
{
	const struct zl_dp_hdr *h = (const void *)m;
	int cfd = s->cl[c].fd;
	if (n < (ssize_t)sizeof *h || h->size != (uint32_t)n) { send_error(cfd, 0); goto out; }
	if (!s->cl[c].hello && h->type != ZL_DP_HELLO) { send_error(cfd, h->type); goto out; }

	switch (h->type) {
	case ZL_DP_HELLO: {
		const struct zl_dp_hello *q = (const void *)m;
		if (n != sizeof *q || q->version != ZL_DP_VERSION) { send_error(cfd, h->type); break; }
		s->cl[c].hello = 1;
		struct zl_dp_welcome w = { { ZL_DP_WELCOME, sizeof w }, ZL_DP_VERSION,
		                           s->scene->w, s->scene->h, s->period_ns };
		send_msg(cfd, &w, sizeof w);
		break;
	}
	case ZL_DP_SURFACE_CREATE: {
		const struct zl_dp_surface_create *q = (const void *)m;
		int slot = -1;
		for (int i = 0; i < ZL_SRV_MAX_SURFACES && slot < 0; i++) if (!s->sf[i].used) slot = i;
		if (n != sizeof *q || slot < 0 || !q->w || !q->h_px || q->w > 8192 || q->h_px > 8192) {
			send_error(cfd, h->type); break;
		}
		struct zl_srv_surface *f = &s->sf[slot];
		*f = (struct zl_srv_surface){ .used = 1, .client = c, .id = s->next_id++,
		                              .x = q->x, .y = q->y, .w = q->w, .h = q->h_px, .cur = -1 };
		struct zl_dp_surface_created r = { { ZL_DP_SURFACE_CREATED, sizeof r }, f->id };
		send_msg(cfd, &r, sizeof r);
		printf("zl-display: app %d ne surface %u banayi: %ux%u at %d,%d\n", c, f->id, f->w, f->h, f->x, f->y);
		break;
	}
	case ZL_DP_BUFFER_ATTACH: {
		const struct zl_dp_buffer_attach *q = (const void *)m;
		struct zl_srv_surface *f = n == sizeof *q ? find(s, c, q->surface) : NULL;
		struct stat st;
		if (!f || fd < 0 || q->buffer >= ZL_DP_MAX_BUFFERS || q->format != ZL_DP_FORMAT_XRGB8888 ||
		    q->stride < f->w * 4 || q->stride % 4 || fstat(fd, &st) ||
		    (uint64_t)st.st_size < (uint64_t)q->stride * f->h || (int)q->buffer == f->cur) {
			send_error(cfd, h->type); break;
		}
		struct zl_srv_buffer *b = &f->buf[q->buffer];
		if (b->valid) munmap(b->px, b->size);
		b->size = (uint64_t)q->stride * f->h;
		b->px = mmap(NULL, b->size, PROT_READ, MAP_SHARED, fd, 0);
		if (b->px == MAP_FAILED) { b->valid = 0; send_error(cfd, h->type); break; }
		b->stride = q->stride / 4; b->valid = 1;
		break;
	}
	case ZL_DP_COMMIT: {
		const struct zl_dp_commit *q = (const void *)m;
		struct zl_srv_surface *f = n == sizeof *q ? find(s, c, q->surface) : NULL;
		if (!f || q->buffer >= ZL_DP_MAX_BUFFERS || !f->buf[q->buffer].valid) { send_error(cfd, h->type); break; }
		int first = f->cur < 0, old = f->cur;
		f->cur = (int)q->buffer;
		/* Purana buffer ab app ka: wo usme agla frame likh sakta hai. */
		if (old >= 0 && old != f->cur) {
			struct zl_dp_release r = { { ZL_DP_RELEASE, sizeof r }, f->id, (uint32_t)old };
			send_msg(cfd, &r, sizeof r);
		}
		int dx = q->dx, dy = q->dy, dw = (int)q->dw, dh = (int)q->dh;
		if (first) { dx = 0; dy = 0; dw = (int)f->w; dh = (int)f->h; }   /* pehli baar poori surface */
		recompose(s, f->x + dx, f->y + dy, dw, dh);
		f->frame_pending = 1;
		s->commits++;
		if (q->input_ts_ns && s->npend < ZL_SRV_MAX_PENDING) s->pend_ts[s->npend++] = q->input_ts_ns;
		break;
	}
	default:
		send_error(cfd, h->type);
	}
out:
	if (fd >= 0) close(fd);   /* mmap ke baad fd ki zaroorat nahi */
}

static void read_client(struct zl_server *s, int c)
{
	for (;;) {
		uint8_t m[ZL_DP_MAX_MSG];
		char cbuf[CMSG_SPACE(sizeof(int))];
		struct iovec iov = { m, sizeof m };
		struct msghdr mh = { .msg_iov = &iov, .msg_iovlen = 1, .msg_control = cbuf, .msg_controllen = sizeof cbuf };
		ssize_t n = recvmsg(s->cl[c].fd, &mh, MSG_DONTWAIT | MSG_CMSG_CLOEXEC);
		if (n == 0 || (n < 0 && errno != EAGAIN && errno != EINTR)) { drop_client(s, c); return; }
		if (n < 0) return;
		int fd = -1;
		for (struct cmsghdr *cm = CMSG_FIRSTHDR(&mh); cm; cm = CMSG_NXTHDR(&mh, cm))
			if (cm->cmsg_level == SOL_SOCKET && cm->cmsg_type == SCM_RIGHTS) memcpy(&fd, CMSG_DATA(cm), sizeof fd);
		handle_msg(s, c, m, n, fd);
	}
}

void zl_server_handle(struct zl_server *s, const struct pollfd *pfd, int n)
{
	for (int i = 0; i < n; i++) {
		if (!pfd[i].revents) continue;
		if (pfd[i].fd == s->listen_fd) {
			int fd;
			while ((fd = accept4(s->listen_fd, NULL, NULL, SOCK_NONBLOCK | SOCK_CLOEXEC)) >= 0) {
				int c = -1;
				for (int k = 0; k < ZL_SRV_MAX_CLIENTS && c < 0; k++) if (s->cl[k].fd < 0) c = k;
				if (c < 0) { close(fd); continue; }
				s->cl[c] = (struct zl_srv_client){ .fd = fd };
				s->clients_seen++;
				printf("zl-display: app %d juda\n", c);
			}
			continue;
		}
		for (int c = 0; c < ZL_SRV_MAX_CLIENTS; c++)
			if (s->cl[c].fd == pfd[i].fd) { read_client(s, c); break; }
	}
}

static int top_surface_at(const struct zl_server *s, int x, int y)
{
	for (int i = ZL_SRV_MAX_SURFACES - 1; i >= 0; i--) {
		const struct zl_srv_surface *f = &s->sf[i];
		if (f->used && f->cur >= 0 && x >= f->x && y >= f->y && x < f->x + (int)f->w && y < f->y + (int)f->h)
			return i;
	}
	return -1;
}

void zl_server_input(struct zl_server *s, const struct zl_pointer *p)
{
	/* Ungli neeche aate waqt jo surface upar hai, ungli uthne tak usi ko saare events
	 * (bahar bhi chali jaye tab bhi). Bina dabaye (mouse hover) jo surface neeche hai use. */
	if (p->down && !s->was_down) s->focus = top_surface_at(s, p->x, p->y);
	else if (!p->down && !s->was_down) s->focus = top_surface_at(s, p->x, p->y);
	int f = s->focus;
	s->was_down = p->down;
	if (f < 0) return;
	struct zl_srv_surface *sf = &s->sf[f];
	struct zl_dp_input e = { { ZL_DP_INPUT, sizeof e }, sf->id, p->x - sf->x, p->y - sf->y,
	                         (uint32_t)p->down, p->last_ts_ns };
	send_msg(s->cl[sf->client].fd, &e, sizeof e);
	if (!p->down) { /* ungli uthi: agli baar phir se dhoondho */ }
}

void zl_server_frame_begin(struct zl_server *s)
{
	int room = ZL_SRV_MAX_PENDING - s->nframe;
	int k = s->npend < room ? s->npend : room;
	memcpy(s->frame_ts + s->nframe, s->pend_ts, (size_t)k * sizeof s->pend_ts[0]);
	s->nframe += k; s->npend = 0;
	for (int i = 0; i < ZL_SRV_MAX_SURFACES; i++)
		if (s->sf[i].frame_pending == 1) s->sf[i].frame_pending = 2;   /* 2 = is frame mein compose hua */
}

int zl_server_flipped(struct zl_server *s, uint64_t ts_flip, uint32_t seq, uint64_t *lat, int cap)
{
	for (int i = 0; i < ZL_SRV_MAX_SURFACES; i++) {
		struct zl_srv_surface *f = &s->sf[i];
		if (!f->used || f->frame_pending != 2) continue;
		f->frame_pending = 0;
		struct zl_dp_frame_done d = { { ZL_DP_FRAME_DONE, sizeof d }, f->id, seq, ts_flip };
		send_msg(s->cl[f->client].fd, &d, sizeof d);
	}
	int n = 0;
	for (int i = 0; i < s->nframe && n < cap; i++)
		if (ts_flip > s->frame_ts[i]) lat[n++] = ts_flip - s->frame_ts[i];
	s->nframe = 0;
	return n;
}

void zl_server_close(struct zl_server *s)
{
	for (int c = 0; c < ZL_SRV_MAX_CLIENTS; c++) if (s->cl[c].fd >= 0) drop_client(s, c);
	if (s->listen_fd >= 0) { close(s->listen_fd); unlink(s->path); }
}
