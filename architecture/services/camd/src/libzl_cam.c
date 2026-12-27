/* App ki taraf: zl-camd se judna, dmabuf map karna, frame lena/chhodna. */
#define _GNU_SOURCE
#include "zl_cam.h"
#include <errno.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <linux/dma-buf.h>

struct zl_cam {
	int fd;
	struct zl_cam_hello h;
	int bfd[ZL_CAM_MAX_BUFS];
	uint8_t *map[ZL_CAM_MAX_BUFS];
};

int zl_cam_open(const char *sock, struct zl_cam **out) { return zl_cam_open_token(sock, -1, out, NULL, 0); }

int zl_cam_open_token(const char *sock, int token_fd, struct zl_cam **out, char *why, size_t why_cap)
{
	if (why && why_cap) why[0] = 0;
	struct zl_cam *c = calloc(1, sizeof *c);
	if (!c) return -ENOMEM;
	for (int i = 0; i < ZL_CAM_MAX_BUFS; i++) c->bfd[i] = -1;
	c->fd = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0);
	struct sockaddr_un sa = { .sun_family = AF_UNIX };
	strncpy(sa.sun_path, sock ? sock : ZL_CAM_SOCK, sizeof sa.sun_path - 1);
	int err = 0;
	if (c->fd < 0 || connect(c->fd, (struct sockaddr *)&sa, sizeof sa)) { err = -errno; goto fail; }
	{	/* OPEN + token */
		struct zl_cam_open_msg om = { ZL_CAM_MSG_OPEN, 0 };
		char ob[CMSG_SPACE(sizeof(int))] = {0};
		struct iovec oi = { &om, sizeof om };
		struct msghdr oh = { .msg_iov = &oi, .msg_iovlen = 1 };
		if (token_fd >= 0) {
			oh.msg_control = ob; oh.msg_controllen = sizeof ob;
			struct cmsghdr *cm = CMSG_FIRSTHDR(&oh);
			cm->cmsg_level = SOL_SOCKET; cm->cmsg_type = SCM_RIGHTS; cm->cmsg_len = CMSG_LEN(sizeof(int));
			memcpy(CMSG_DATA(cm), &token_fd, sizeof(int));
		}
		if (sendmsg(c->fd, &oh, MSG_NOSIGNAL) != sizeof om) { err = -errno; goto fail; }
	}
	union { struct zl_cam_hello h; struct zl_cam_bye_msg b; } u;
	char cb[CMSG_SPACE(sizeof(int) * ZL_CAM_MAX_BUFS)];
	struct iovec iov = { &u, sizeof u };
	struct msghdr mh = { .msg_iov = &iov, .msg_iovlen = 1, .msg_control = cb, .msg_controllen = sizeof cb };
	ssize_t n = recvmsg(c->fd, &mh, MSG_CMSG_CLOEXEC);
	if (n >= 8 && u.b.type == ZL_CAM_MSG_BYE) {
		err = -(int)u.b.err;
		if (why && why_cap && n == sizeof u.b) snprintf(why, why_cap, "%.*s", (int)sizeof u.b.why, u.b.why);
		goto fail;
	}
	memcpy(&c->h, &u.h, sizeof c->h);
	if (n != sizeof c->h || c->h.type != ZL_CAM_MSG_HELLO || c->h.nbuf > ZL_CAM_MAX_BUFS) { err = n < 0 ? -errno : -EPROTO; goto fail; }
	struct cmsghdr *cm = CMSG_FIRSTHDR(&mh);
	if (!cm || cm->cmsg_type != SCM_RIGHTS || cm->cmsg_len != CMSG_LEN(sizeof(int) * c->h.nbuf)) { err = -EPROTO; goto fail; }
	memcpy(c->bfd, CMSG_DATA(cm), sizeof(int) * c->h.nbuf);
	for (uint32_t i = 0; i < c->h.nbuf; i++) {
		void *p = mmap(NULL, c->h.size, PROT_READ, MAP_SHARED, c->bfd[i], 0);
		if (p == MAP_FAILED) { err = -errno; goto fail; }
		c->map[i] = p;
	}
	*out = c;
	return 0;
fail:
	zl_cam_close(c);
	return err;
}

const struct zl_cam_hello *zl_cam_info(const struct zl_cam *c) { return &c->h; }
int zl_cam_fd(const struct zl_cam *c) { return c->fd; }
int zl_cam_buf_fd(const struct zl_cam *c, uint32_t i) { return i < c->h.nbuf ? c->bfd[i] : -1; }

int zl_cam_next(struct zl_cam *c, struct zl_cam_frame *f, int timeout_ms)
{
	struct pollfd p = { c->fd, POLLIN, 0 };
	int r = poll(&p, 1, timeout_ms);
	if (r <= 0) return r < 0 ? -errno : 0;
	union { struct zl_cam_frame_msg f; struct zl_cam_bye_msg b; } u;
	ssize_t n = recv(c->fd, &u, sizeof u, 0);
	if (n == 0) return -ECONNRESET;
	if (n < 0) return -errno;
	if (n >= 8 && u.b.type == ZL_CAM_MSG_BYE) return -(int)u.b.err;
	struct zl_cam_frame_msg m = u.f;
	if (n != sizeof m || m.type != ZL_CAM_MSG_FRAME || m.index >= c->h.nbuf) return -EPROTO;
	struct dma_buf_sync s = { DMA_BUF_SYNC_START | DMA_BUF_SYNC_READ };
	ioctl(c->bfd[m.index], DMA_BUF_IOCTL_SYNC, &s);
	*f = (struct zl_cam_frame){ c->map[m.index], m.index, m.bytes, m.seq, m.ts_ns, m.dq_ns };
	return 1;
}

int zl_cam_release(struct zl_cam *c, const struct zl_cam_frame *f)
{
	struct dma_buf_sync s = { DMA_BUF_SYNC_END | DMA_BUF_SYNC_READ };
	ioctl(c->bfd[f->index], DMA_BUF_IOCTL_SYNC, &s);
	struct zl_cam_rel_msg m = { ZL_CAM_MSG_REL, f->index, f->seq };
	return send(c->fd, &m, sizeof m, MSG_NOSIGNAL) == sizeof m ? 0 : -errno;
}

void zl_cam_close(struct zl_cam *c)
{
	if (!c) return;
	for (int i = 0; i < ZL_CAM_MAX_BUFS; i++) {
		if (c->map[i]) munmap(c->map[i], c->h.size);
		if (c->bfd[i] >= 0) close(c->bfd[i]);
	}
	if (c->fd >= 0) close(c->fd);
	free(c);
}
