/* zl-camd: V4L2 capture -> dmabuf, bina copy kai apps tak. Niyam: include/zl_cam.h */
#define _GNU_SOURCE
#include "zl_cam.h"
#include "zl_cap.h"
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <linux/videodev2.h>

#define MAX_CLIENTS ((ZL_CAM_MAX_BUFS - 2) / ZL_CAM_MAX_HELD)   /* 3: driver ke paas hamesha 2 buffer */

struct client { int fd, active, token; uid_t uid; pid_t pid; uint32_t held; uint64_t frames, skipped, since; };
struct buf { int dmafd; int refs; int queued; uint64_t seq; };

static volatile sig_atomic_t stop_flag;
static void on_sig(int s) { (void)s; stop_flag = 1; }
static uint64_t now_ns(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1000000000ull + t.tv_nsec; }
static int xioctl(int fd, unsigned long r, void *a) { int e; do e = ioctl(fd, r, a); while (e < 0 && errno == EINTR); return e; }

struct camd {
	int vfd, lfd, streaming;
	const char *dev, *sock, *status;
	struct zl_cam_hello hello;
	struct buf b[ZL_CAM_MAX_BUFS];
	struct client c[MAX_CLIENTS];
	uid_t allow[16]; int nallow;
	uint64_t frames, dropped_none, starts;
	uint64_t win_t0, win_n; double fps;
	uint64_t last_status;
	const char *cap_sock, *node;
	struct zl_cap_verifier *ver; uint64_t ver_retry;
	uint64_t denied, revoked;
};

static int open_device(struct camd *d, const char *want)
{
	char p[32];
	for (int i = 0; i < 32; i++) {
		if (want) snprintf(p, sizeof p, "%s", want); else snprintf(p, sizeof p, "/dev/video%d", i);
		int fd = open(p, O_RDWR | O_CLOEXEC | O_NONBLOCK);
		if (fd >= 0) {
			struct v4l2_capability cap = {0};
			uint32_t caps = 0;
			if (!xioctl(fd, VIDIOC_QUERYCAP, &cap))
				caps = (cap.capabilities & V4L2_CAP_DEVICE_CAPS) ? cap.device_caps : cap.capabilities;
			if ((caps & V4L2_CAP_VIDEO_CAPTURE) && (caps & V4L2_CAP_STREAMING) && !(caps & V4L2_CAP_VIDEO_M2M)) {
				snprintf(d->hello.card, sizeof d->hello.card, "%s", (char *)cap.card);
				d->dev = strdup(p);
				return fd;
			}
			close(fd);
		}
		if (want) break;
	}
	return -1;
}

static int setup(struct camd *d, const char *want, uint32_t w, uint32_t h, uint32_t fourcc, uint32_t fps, int nbuf)
{
	d->vfd = open_device(d, want);
	if (d->vfd < 0) { fprintf(stderr, "zl-camd: capture camera nahi mila (%s)\n", want ? want : "/dev/video*"); return -1; }
	struct v4l2_format f = { .type = V4L2_BUF_TYPE_VIDEO_CAPTURE };
	f.fmt.pix.width = w; f.fmt.pix.height = h; f.fmt.pix.pixelformat = fourcc; f.fmt.pix.field = V4L2_FIELD_NONE;
	if (xioctl(d->vfd, VIDIOC_S_FMT, &f)) { perror("zl-camd: S_FMT"); return -1; }
	xioctl(d->vfd, VIDIOC_G_FMT, &f);
	d->hello.width = f.fmt.pix.width; d->hello.height = f.fmt.pix.height; d->hello.fourcc = f.fmt.pix.pixelformat;
	d->hello.stride = f.fmt.pix.bytesperline; d->hello.size = f.fmt.pix.sizeimage;
	struct v4l2_streamparm sp = { .type = V4L2_BUF_TYPE_VIDEO_CAPTURE };
	sp.parm.capture.timeperframe.numerator = 1; sp.parm.capture.timeperframe.denominator = fps;
	xioctl(d->vfd, VIDIOC_S_PARM, &sp);
	if (!xioctl(d->vfd, VIDIOC_G_PARM, &sp) && sp.parm.capture.timeperframe.numerator) {
		d->hello.fps_num = sp.parm.capture.timeperframe.denominator; d->hello.fps_den = sp.parm.capture.timeperframe.numerator;
	} else { d->hello.fps_num = fps; d->hello.fps_den = 1; }
	struct v4l2_requestbuffers rb = { .count = nbuf, .type = V4L2_BUF_TYPE_VIDEO_CAPTURE, .memory = V4L2_MEMORY_MMAP };
	if (xioctl(d->vfd, VIDIOC_REQBUFS, &rb) || rb.count < 4) { perror("zl-camd: REQBUFS"); return -1; }
	if (rb.count > ZL_CAM_MAX_BUFS) rb.count = ZL_CAM_MAX_BUFS;
	d->hello.nbuf = rb.count;
	for (uint32_t i = 0; i < rb.count; i++) {
		struct v4l2_exportbuffer e = { .type = V4L2_BUF_TYPE_VIDEO_CAPTURE, .index = i, .flags = O_RDONLY | O_CLOEXEC };
		if (xioctl(d->vfd, VIDIOC_EXPBUF, &e)) { perror("zl-camd: EXPBUF (dmabuf)"); return -1; }
		d->b[i].dmafd = e.fd;
	}
	return 0;
}

static int qbuf(struct camd *d, uint32_t i)
{
	struct v4l2_buffer vb = { .type = V4L2_BUF_TYPE_VIDEO_CAPTURE, .memory = V4L2_MEMORY_MMAP, .index = i };
	if (xioctl(d->vfd, VIDIOC_QBUF, &vb)) return -errno;
	d->b[i].queued = 1;
	return 0;
}

static void stream(struct camd *d, int on)
{
	int t = V4L2_BUF_TYPE_VIDEO_CAPTURE;
	if (on && !d->streaming) {
		for (uint32_t i = 0; i < d->hello.nbuf; i++) if (!d->b[i].queued && !d->b[i].refs) qbuf(d, i);
		if (xioctl(d->vfd, VIDIOC_STREAMON, &t)) { perror("zl-camd: STREAMON"); return; }
		d->streaming = 1; d->starts++; d->win_t0 = now_ns(); d->win_n = 0; d->fps = 0;
		fprintf(stderr, "zl-camd: camera chalu (app aaya)\n");
	} else if (!on && d->streaming) {
		xioctl(d->vfd, VIDIOC_STREAMOFF, &t);             /* saare buffers driver se wapas */
		for (uint32_t i = 0; i < d->hello.nbuf; i++) d->b[i].queued = 0;
		d->streaming = 0; d->fps = 0;
		fprintf(stderr, "zl-camd: camera band (koi app nahi)\n");
	}
}

static int nclients(struct camd *d) { int n = 0; for (int i = 0; i < MAX_CLIENTS; i++) n += d->c[i].fd >= 0 && d->c[i].active; return n; }

static void unhold(struct camd *d, struct client *c, uint32_t i)
{
	if (!(c->held & (1u << i))) return;
	c->held &= ~(1u << i);
	if (--d->b[i].refs == 0 && d->streaming) qbuf(d, i);
}

static void drop_client(struct camd *d, struct client *c)
{
	for (uint32_t i = 0; i < d->hello.nbuf; i++) unhold(d, c, i);
	close(c->fd); c->fd = -1; c->held = 0; c->active = 0;
	if (!nclients(d)) stream(d, 0);
}

static int system_uid(struct camd *d, uid_t u)          /* bina token: root, khud, --allow-uids */
{
	if (u == 0 || u == getuid()) return 1;
	for (int i = 0; i < d->nallow; i++) if (d->allow[i] == u) return 1;
	return 0;
}

static void bye(int fd, int err, const char *why)
{
	struct zl_cam_bye_msg m = { ZL_CAM_MSG_BYE, (uint32_t)err, "" };
	snprintf(m.why, sizeof m.why, "%s", why ? why : "");
	send(fd, &m, sizeof m, MSG_NOSIGNAL | MSG_DONTWAIT);
	close(fd);
}

static struct zl_cap_verifier *verifier(struct camd *d)
{
	if (!d->ver && now_ns() >= d->ver_retry) {
		if (zl_cap_verifier_connect(d->cap_sock, &d->ver)) { d->ver = NULL; d->ver_retry = now_ns() + 500000000ull; }
	}
	return d->ver;
}

static void accept_one(struct camd *d)
{
	int fd = accept4(d->lfd, NULL, NULL, SOCK_CLOEXEC | SOCK_NONBLOCK);
	if (fd < 0) return;
	struct ucred cr; socklen_t l = sizeof cr;
	if (getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &cr, &l)) { close(fd); return; }
	struct client *c = NULL;
	for (int i = 0; i < MAX_CLIENTS; i++) if (d->c[i].fd < 0) { c = &d->c[i]; break; }
	if (!c) { bye(fd, EBUSY, "camera pe pehle se 3 apps"); return; }
	*c = (struct client){ .fd = fd, .uid = cr.uid, .pid = cr.pid, .since = now_ns() };   /* OPEN ka intezaar */
}

/* app ka pehla sandesh: OPEN (+ token). Ijazat jaancho, phir HELLO + saare dmabuf fds (sirf padhne wale) */
static void on_open(struct camd *d, struct client *c)
{
	struct zl_cam_open_msg om; int tok = -1;
	char ob[CMSG_SPACE(sizeof(int) * 4)];
	struct iovec oi = { &om, sizeof om };
	struct msghdr oh = { .msg_iov = &oi, .msg_iovlen = 1, .msg_control = ob, .msg_controllen = sizeof ob };
	ssize_t n = recvmsg(c->fd, &oh, MSG_DONTWAIT | MSG_CMSG_CLOEXEC);
	if (n < 0 && (errno == EAGAIN || errno == EINTR)) return;
	for (struct cmsghdr *cm = CMSG_FIRSTHDR(&oh); n > 0 && cm; cm = CMSG_NXTHDR(&oh, cm))
		if (cm->cmsg_type == SCM_RIGHTS) {
			int *f = (int *)CMSG_DATA(cm), k = (cm->cmsg_len - CMSG_LEN(0)) / sizeof(int);
			for (int i = 0; i < k; i++) { if (tok < 0) tok = f[i]; else close(f[i]); }
		}
	int fd = c->fd;
	if (n != sizeof om || om.type != ZL_CAM_MSG_OPEN) { if (tok >= 0) close(tok); close(fd); c->fd = -1; return; }
	char why[96] = "";
	int err = 0;
	if (!system_uid(d, c->uid)) {
		struct zl_cap_verifier *v = verifier(d);
		uint32_t rate = d->hello.fps_den ? (d->hello.fps_num + d->hello.fps_den - 1) / d->hello.fps_den : 30;
		if (tok < 0) { err = EACCES; snprintf(why, sizeof why, "%s ke liye zl-capd token chahiye", d->node); }
		else if (!v) { err = EACCES; snprintf(why, sizeof why, "zl-capd se baat nahi, camera band"); }
		else {
			int e = zl_cap_verify(v, tok, c->uid, d->node, ZL_CAP_READ | ZL_CAP_STREAM, rate, NULL, why, sizeof why);
			if (e == -ECONNRESET) { zl_cap_verifier_close(d->ver); d->ver = NULL; }
			if (e) { err = e == -ERANGE ? ERANGE : e == -EKEYEXPIRED ? EKEYEXPIRED : e == -EKEYREVOKED ? EKEYREVOKED : EACCES;
			         if (!why[0]) snprintf(why, sizeof why, "token sahi nahi"); }
		}
		c->token = 1;
	}
	if (tok >= 0) close(tok);
	if (err) {
		fprintf(stderr, "zl-camd: uid %u pid %d ko camera nahi: %s\n", c->uid, c->pid, why);
		d->denied++; c->fd = -1; bye(fd, err, why); return;
	}
	struct zl_cam_hello h = d->hello; h.type = ZL_CAM_MSG_HELLO;
	char cb[CMSG_SPACE(sizeof(int) * ZL_CAM_MAX_BUFS)] = {0};
	struct iovec iov = { &h, sizeof h };
	struct msghdr mh = { .msg_iov = &iov, .msg_iovlen = 1, .msg_control = cb, .msg_controllen = CMSG_SPACE(sizeof(int) * h.nbuf) };
	struct cmsghdr *cm = CMSG_FIRSTHDR(&mh);
	cm->cmsg_level = SOL_SOCKET; cm->cmsg_type = SCM_RIGHTS; cm->cmsg_len = CMSG_LEN(sizeof(int) * h.nbuf);
	for (uint32_t i = 0; i < h.nbuf; i++) ((int *)CMSG_DATA(cm))[i] = d->b[i].dmafd;
	if (sendmsg(fd, &mh, MSG_NOSIGNAL) < 0) { close(fd); c->fd = -1; return; }
	c->active = 1;
	stream(d, 1);
}

static void on_revokes(struct camd *d)
{
	uid_t uid; char node[128]; int r;
	while (d->ver && (r = zl_cap_verifier_next_revoke(d->ver, &uid, node, sizeof node)) == 1) {
		if (node[0] && strcmp(node, d->node)) continue;
		for (int i = 0; i < MAX_CLIENTS; i++) {
			struct client *c = &d->c[i];
			if (c->fd < 0 || !c->active || !c->token || c->uid != uid) continue;
			fprintf(stderr, "zl-camd: uid %u pid %d ki camera ijazat wapas, band\n", c->uid, c->pid);
			bye(dup(c->fd), EKEYREVOKED, "user ne camera ki ijazat wapas li");
			drop_client(d, c); d->revoked++;
		}
	}
	if (d->ver && r < 0) { zl_cap_verifier_close(d->ver); d->ver = NULL; d->ver_retry = now_ns() + 500000000ull; }
}

static void on_frame(struct camd *d)
{
	struct v4l2_buffer vb = { .type = V4L2_BUF_TYPE_VIDEO_CAPTURE, .memory = V4L2_MEMORY_MMAP };
	while (!xioctl(d->vfd, VIDIOC_DQBUF, &vb)) {
		uint32_t i = vb.index;
		d->b[i].queued = 0; d->b[i].seq = vb.sequence; d->frames++; d->win_n++;
		struct zl_cam_frame_msg m = { ZL_CAM_MSG_FRAME, i, vb.bytesused, vb.flags, vb.sequence,
			vb.timestamp.tv_sec * 1000000000ull + vb.timestamp.tv_usec * 1000ull, now_ns() };
		for (int k = 0; k < MAX_CLIENTS; k++) {
			struct client *c = &d->c[k];
			if (c->fd < 0 || !c->active) continue;
			if (__builtin_popcount(c->held) >= ZL_CAM_MAX_HELD) { c->skipped++; continue; }   /* dheema app: skip */
			if (send(c->fd, &m, sizeof m, MSG_NOSIGNAL | MSG_DONTWAIT) != sizeof m) { c->skipped++; continue; }
			c->held |= 1u << i; d->b[i].refs++; c->frames++;
		}
		if (!d->b[i].refs) { d->dropped_none++; qbuf(d, i); }
		vb = (struct v4l2_buffer){ .type = V4L2_BUF_TYPE_VIDEO_CAPTURE, .memory = V4L2_MEMORY_MMAP };
	}
	uint64_t t = now_ns();
	if (t - d->win_t0 >= 1000000000ull) { d->fps = d->win_n * 1e9 / (double)(t - d->win_t0); d->win_t0 = t; d->win_n = 0; }
}

static void on_client(struct camd *d, struct client *c)
{
	if (!c->active) { on_open(d, c); return; }
	struct zl_cam_rel_msg m;
	for (;;) {
		ssize_t n = recv(c->fd, &m, sizeof m, MSG_DONTWAIT);
		if (n == 0 || (n < 0 && errno != EAGAIN && errno != EINTR)) { drop_client(d, c); return; }
		if (n < 0) return;
		if (n == sizeof m && m.type == ZL_CAM_MSG_REL && m.index < d->hello.nbuf) unhold(d, c, m.index);
	}
}

static void write_status(struct camd *d)
{
	if (!d->status) return;
	char tmp[256]; snprintf(tmp, sizeof tmp, "%s.tmp", d->status);
	FILE *f = fopen(tmp, "w"); if (!f) return;
	const struct zl_cam_hello *h = &d->hello;
	fprintf(f, "state %s clients %d\n", d->streaming ? "on" : "off", nclients(d));
	fprintf(f, "device %s card \"%s\"\n", d->dev, h->card);
	fprintf(f, "format %ux%u %.4s stride %u size %u fps %u/%u buffers %u\n", h->width, h->height, (char *)&h->fourcc,
	        h->stride, h->size, h->fps_num, h->fps_den, h->nbuf);
	fprintf(f, "frames %llu fps_now %.1f starts %llu unused %llu\n", (unsigned long long)d->frames, d->fps,
	        (unsigned long long)d->starts, (unsigned long long)d->dropped_none);
	fprintf(f, "node %s zl-capd %s denied %llu revoked %llu\n", d->node, d->ver ? "juda" : "nahi",
	        (unsigned long long)d->denied, (unsigned long long)d->revoked);
	for (int i = 0; i < MAX_CLIENTS; i++) if (d->c[i].fd >= 0 && d->c[i].active)
		fprintf(f, "client uid %u pid %d %s frames %llu skipped %llu held %d\n", d->c[i].uid, d->c[i].pid, d->c[i].token ? "token" : "system",
		        (unsigned long long)d->c[i].frames, (unsigned long long)d->c[i].skipped, __builtin_popcount(d->c[i].held));
	fclose(f); rename(tmp, d->status);
}

static void usage(void)
{
	fprintf(stderr, "zl-camd [--dev /dev/videoN] [--size 640x360] [--fourcc YUYV] [--fps 30] [--buffers 8]\n"
	                "        [--allow-uids 1000,1001 (bina token)] [--node %s] [--cap-verify-sock %s]\n"
	                "        [--sock %s] [--status %s]\n", ZL_CAM_NODE, ZL_CAP_VERIFY_SOCK, ZL_CAM_SOCK, ZL_CAM_STATUS);
}

int zl_camd_main(int argc, char **argv)
{
	struct camd d = { .vfd = -1, .lfd = -1, .sock = ZL_CAM_SOCK, .status = ZL_CAM_STATUS,
	                 .cap_sock = ZL_CAP_VERIFY_SOCK, .node = ZL_CAM_NODE };
	for (int i = 0; i < MAX_CLIENTS; i++) d.c[i].fd = -1;
	const char *want = NULL; uint32_t w = 640, h = 360, fps = 30, fourcc = V4L2_PIX_FMT_YUYV; int nbuf = ZL_CAM_MAX_BUFS;
	for (int i = 1; i < argc; i++) {
		const char *a = argv[i], *v = i + 1 < argc ? argv[i + 1] : NULL;
		if (!strcmp(a, "--dev") && v) want = argv[++i];
		else if (!strcmp(a, "--size") && v) { if (sscanf(v, "%ux%u", &w, &h) != 2) { usage(); return 2; } i++; }
		else if (!strcmp(a, "--fourcc") && v && strlen(v) == 4) { fourcc = v4l2_fourcc(v[0], v[1], v[2], v[3]); i++; }
		else if (!strcmp(a, "--fps") && v) { fps = atoi(argv[++i]); if (!fps) fps = 30; }
		else if (!strcmp(a, "--buffers") && v) nbuf = atoi(argv[++i]);
		else if (!strcmp(a, "--allow-uids") && v) {
			char *s = strdup(argv[++i]), *sv, *t;
			for (t = strtok_r(s, ",", &sv); t && d.nallow < 16; t = strtok_r(NULL, ",", &sv)) d.allow[d.nallow++] = atoi(t);
			free(s);
		}
		else if (!strcmp(a, "--sock") && v) d.sock = argv[++i];
		else if (!strcmp(a, "--node") && v) d.node = argv[++i];
		else if (!strcmp(a, "--cap-verify-sock") && v) d.cap_sock = argv[++i];
		else if (!strcmp(a, "--status") && v) d.status = argv[++i];
		else { usage(); return 2; }
	}
	if (nbuf < 4 || nbuf > ZL_CAM_MAX_BUFS) nbuf = ZL_CAM_MAX_BUFS;
	if (setup(&d, want, w, h, fourcc, fps, nbuf)) return 1;

	mkdir("/run", 0755); mkdir("/run/zl", 0755);
	struct sockaddr_un sa = { .sun_family = AF_UNIX };
	snprintf(sa.sun_path, sizeof sa.sun_path, "%s", d.sock);
	unlink(d.sock);
	d.lfd = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
	if (d.lfd < 0 || bind(d.lfd, (struct sockaddr *)&sa, sizeof sa) || listen(d.lfd, 8)) { perror("zl-camd: socket"); return 1; }
	chmod(d.sock, 0666);                                /* ijazat uid se, SO_PEERCRED */
	signal(SIGTERM, on_sig); signal(SIGINT, on_sig); signal(SIGPIPE, SIG_IGN);
	fprintf(stderr, "zl-camd: %s \"%s\" %ux%u %.4s %u buffers, %s\n", d.dev, d.hello.card, d.hello.width, d.hello.height,
	        (char *)&d.hello.fourcc, d.hello.nbuf, d.sock);
	write_status(&d);

	while (!stop_flag) {
		struct pollfd p[3 + MAX_CLIENTS]; struct client *who[3 + MAX_CLIENTS]; int n = 0;
		verifier(&d);
		p[n++] = (struct pollfd){ d.lfd, POLLIN, 0 };
		int vi = -1, ri = -1;
		if (d.streaming) { vi = n; p[n++] = (struct pollfd){ d.vfd, POLLIN, 0 }; }
		if (d.ver) { ri = n; p[n++] = (struct pollfd){ zl_cap_verifier_fd(d.ver), POLLIN, 0 }; }
		int first = n;
		for (int i = 0; i < MAX_CLIENTS; i++) if (d.c[i].fd >= 0) { who[n] = &d.c[i]; p[n++] = (struct pollfd){ d.c[i].fd, POLLIN, 0 }; }
		int r = poll(p, n, 200);
		if (r < 0 && errno != EINTR) break;
		if (r > 0) {
			if (p[0].revents) accept_one(&d);
			if (vi >= 0 && p[vi].revents & POLLIN) on_frame(&d);
			if (ri >= 0 && p[ri].revents) on_revokes(&d);
			for (int i = first; i < n; i++) if (p[i].revents && who[i]->fd == p[i].fd) on_client(&d, who[i]);
		}
		uint64_t t = now_ns();
		for (int i = 0; i < MAX_CLIENTS; i++)                      /* OPEN 1 s mein nahi aaya: band */
			if (d.c[i].fd >= 0 && !d.c[i].active && t - d.c[i].since > 1000000000ull) { close(d.c[i].fd); d.c[i].fd = -1; }
		if (t - d.last_status > 200000000ull) { write_status(&d); d.last_status = t; }
	}
	for (int i = 0; i < MAX_CLIENTS; i++) if (d.c[i].fd >= 0) drop_client(&d, &d.c[i]);
	stream(&d, 0);
	write_status(&d);
	unlink(d.sock);
	fprintf(stderr, "zl-camd: band\n");
	return 0;
}
