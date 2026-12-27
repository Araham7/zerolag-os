/* zl_audio.c: libzl-audio client. API: ../include/zl_audio.h */
#define _GNU_SOURCE
#include "zl_audio.h"
#include "zl_hw.h"
#include "zl_ring_hot.h"
#include <errno.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

struct zl_audio_play { struct zl_ring *ring; int fd; uint32_t seq; int ch; };

int zl_audio_play_open(const char *sock, const char *name, uint32_t slots, struct zl_audio_play **out, char *why, int why_cap)
{
	return zl_audio_play_open_ch(sock, name, slots, 1, out, why, why_cap);
}

int zl_audio_play_channels(const struct zl_audio_play *p) { return p->ch; }

int zl_audio_play_open_ch(const char *sock, const char *name, uint32_t slots, int channels, struct zl_audio_play **out,
                          char *why, int why_cap)
{
	if (why && why_cap) why[0] = 0;
	if (!slots) slots = 64;
	if (slots < 4 || slots > 1024 || (slots & (slots - 1)) || (channels != 1 && channels != 2)) return -EINVAL;
	struct zl_audio_play *p = calloc(1, sizeof *p);
	if (!p) return -ENOMEM;
	p->ch = channels;
	int fmt = channels == 2 ? ZL_FMT_PCM_S16_48K_1MS_STEREO : ZL_FMT_PCM_S16_48K_1MS;
	struct zl_ring_params rp = { .name = name ? name : "app", .slot_payload = (uint32_t)(channels * sizeof(struct zl_hw_pcm)),
	                             .slot_count = slots, .policy = ZL_POLICY_DROP_NEWEST, .sample_format = (uint32_t)fmt,
	                             .flags = ZL_RING_NO_MLOCK, .schema_hash = zl_hw_schema_hash(fmt, "pcm"), .period_ns = 1000000 };
	int e = zl_ring_create(&rp, &p->ring);
	if (e) { free(p); return e; }
	int pfd; uint32_t idx;
	if ((e = zl_ring_reader_alloc(p->ring, ZL_RD_RELIABLE, &pfd, &idx))) goto fail;
	p->fd = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0);
	struct sockaddr_un a = { .sun_family = AF_UNIX };
	snprintf(a.sun_path, sizeof a.sun_path, "%s", sock ? sock : ZL_AUDIO_PLAY_SOCK);
	if (p->fd < 0 || connect(p->fd, (struct sockaddr *)&a, sizeof a)) { e = -errno; close(pfd); goto fail; }
	char m[64]; int ml = snprintf(m, sizeof m, "PLAY name=%.40s", name ? name : "app");
	for (char *c = m + 10; *c; c++) if (*c == ' ' || *c == '\n') *c = '_';
	int fds[2] = { zl_ring_data_fd(p->ring), pfd };
	char cb[CMSG_SPACE(sizeof fds)]; memset(cb, 0, sizeof cb);
	struct iovec iov = { m, (size_t)ml };
	struct msghdr mh = { .msg_iov = &iov, .msg_iovlen = 1, .msg_control = cb, .msg_controllen = sizeof cb };
	struct cmsghdr *cm = CMSG_FIRSTHDR(&mh);
	cm->cmsg_level = SOL_SOCKET; cm->cmsg_type = SCM_RIGHTS; cm->cmsg_len = CMSG_LEN(sizeof fds);
	memcpy(CMSG_DATA(cm), fds, sizeof fds);
	if (sendmsg(p->fd, &mh, MSG_NOSIGNAL) < 0) { e = -errno; close(pfd); goto fail; }
	close(pfd);
	struct pollfd pf = { p->fd, POLLIN, 0 };
	if (poll(&pf, 1, 2000) <= 0) { e = -ETIMEDOUT; goto fail; }
	char r[256]; ssize_t n = recv(p->fd, r, sizeof r - 1, 0);
	if (n <= 0) { e = -ECONNRESET; goto fail; }
	r[n] = 0;
	if (strncmp(r, "OK", 2)) {
		if (why && why_cap) snprintf(why, (size_t)why_cap, "%s", r);
		e = strstr(r, "why=full") ? -EBUSY : -EPERM; goto fail;
	}
	zl_ring_reader_activate(p->ring, idx);       /* ab zl-audiod padh raha hai: jagah ka hisaab isi se */
	*out = p;
	return 0;
fail:
	if (p->fd > 0) close(p->fd);
	zl_ring_destroy(p->ring);
	free(p);
	return e;
}

uint32_t zl_audio_play_queued(const struct zl_audio_play *p)
{
	uint32_t q = 0;
	for (uint32_t i = 0; i < ZL_MAX_READERS; i++) {
		if (!(atomic_load(&p->ring->active_mask) & (1u << i))) continue;
		uint64_t t = atomic_load(&p->ring->rpage[i]->tail);
		q = (uint32_t)(p->ring->head_local - t);
	}
	return q;
}

int zl_audio_play_write(struct zl_audio_play *p, const int16_t *frames, int wait_ms)
{
	for (int w = 0; ; w++) {
		if (zl__room(p->ring, p->ring->head_local)) {
			zl_ring_push(p->ring, frames, (uint16_t)(p->ch * sizeof(struct zl_hw_pcm)), zl_now_ns(), p->seq++, 0);
			return 0;
		}
		struct pollfd pf = { p->fd, POLLIN, 0 };           /* zl-audiod gaya? (socket band) */
		if (poll(&pf, 1, 0) > 0 && (pf.revents & (POLLHUP | POLLERR | POLLIN))) {
			char c; if (recv(p->fd, &c, 1, MSG_DONTWAIT) <= 0) return -EPIPE;
		}
		if (w >= wait_ms) return -EAGAIN;
		struct timespec ts = { 0, 1000000 }; nanosleep(&ts, NULL);
	}
}

int zl_audio_play_volume(struct zl_audio_play *p, float db)
{
	char m[48]; int l = snprintf(m, sizeof m, "VOLUME db=%.2f", (double)db);
	return send(p->fd, m, (size_t)l, MSG_NOSIGNAL) < 0 ? -errno : 0;
}

int zl_audio_volume_by_id(const char *sock, uint32_t id, float db)
{
	int fd = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0);
	if (fd < 0) return -errno;
	struct sockaddr_un a = { .sun_family = AF_UNIX };
	snprintf(a.sun_path, sizeof a.sun_path, "%s", sock ? sock : ZL_AUDIO_PLAY_SOCK);
	char m[64]; int l = snprintf(m, sizeof m, "VOLUME id=%u db=%.2f", id, (double)db), e = 0;
	if (connect(fd, (struct sockaddr *)&a, sizeof a) || send(fd, m, (size_t)l, MSG_NOSIGNAL) < 0) e = -errno;
	else {
		struct pollfd pf = { fd, POLLIN, 0 }; char r[128];
		if (poll(&pf, 1, 2000) <= 0) e = -ETIMEDOUT;
		else { ssize_t n = recv(fd, r, sizeof r - 1, 0); if (n <= 0) e = -ECONNRESET; else { r[n] = 0; if (strncmp(r, "OK", 2)) e = -ENOENT; } }
	}
	close(fd);
	return e;
}

void zl_audio_play_close(struct zl_audio_play *p)
{
	if (!p) return;
	close(p->fd);
	zl_ring_destroy(p->ring);
	free(p);
}
