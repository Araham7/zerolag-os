/* zl_cap.c: libzl-cap ka client/verifier/admin side. API: ../include/zl_cap.h */
#define _GNU_SOURCE
#include "zl_cap.h"
#include "zl_ring_ctl.h"
#include "zl_ring_proto.h"
#include <errno.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/socket.h>
#include <sys/un.h>

static int cap_connect(const char *path)
{
	int fd = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0);
	if (fd < 0) return -errno;
	struct sockaddr_un a = { .sun_family = AF_UNIX };
	if (strlen(path) >= sizeof a.sun_path) { close(fd); return -ENAMETOOLONG; }
	snprintf(a.sun_path, sizeof a.sun_path, "%s", path);
	if (connect(fd, (struct sockaddr *)&a, sizeof a)) { int e = -errno; close(fd); return e; }
	return fd;
}

static uint64_t now_ms(void)
{
	struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint64_t)ts.tv_sec * 1000 + (uint64_t)ts.tv_nsec / 1000000;
}

struct revq { uid_t uid; char node[ZL_NAME_MAX + 1]; };
struct zl_cap_verifier { int fd; uint32_t req; struct revq q[16]; int nq; int dead; };

static void push_revoke(struct zl_cap_verifier *v, const struct zl_msg *m)
{
	if (v->nq == 16) { memmove(v->q, v->q + 1, sizeof(v->q[0]) * 15); v->nq = 15; }
	v->q[v->nq].uid = m->uid;
	snprintf(v->q[v->nq].node, sizeof v->q[0].node, "%s", ZL_HAS(m, ZL_T_NODE) ? m->node : "");
	v->nq++;
}

/* request bhejo, req_id wala jawab lao (beech ke revoke events queue mein). fd: jawab ka ek fd (ya NULL) */
static int rpc(int fd, struct zl_msg_builder *b, const int *sfd, int nsfd, uint8_t want, struct zl_msg *m,
               int *rfd, char *reason, size_t rcap, struct zl_cap_verifier *v)
{
	uint32_t req; memcpy(&req, b->buf + offsetof(struct zl_msg_hdr, req_id), 4);
	long n = zl_mb_finish(b);
	if (n < 0) return (int)n;
	int e = zl_msg_send(fd, b->buf, (size_t)n, sfd, nsfd, 0);
	if (e) return e == -EPIPE ? -ECONNRESET : e;
	uint64_t dl = now_ms() + 1000;
	for (;;) {
		uint64_t now = now_ms();
		if (now >= dl) return -ETIMEDOUT;
		struct pollfd pf = { fd, POLLIN, 0 };
		int r = poll(&pf, 1, (int)(dl - now));
		if (r < 0 && errno == EINTR) continue;
		if (r <= 0) return -ETIMEDOUT;
		uint8_t buf[ZL_MSG_MAX]; int fds[ZL_MSG_MAX_FDS], nf = 0;
		int got = zl_msg_recv(fd, buf, sizeof buf, fds, &nf);
		if (got == 0) { if (v) v->dead = 1; return -ECONNRESET; }
		if (got < 0) return got;
		if (zl_msg_parse(buf, (size_t)got, m) || (int)m->n_fds != nf) { for (int i = 0; i < nf; i++) close(fds[i]); return -EBADMSG; }
		if (m->req_id == 0 && m->type == ZL_MSG_CAP_REVOKE && v) { for (int i = 0; i < nf; i++) close(fds[i]); push_revoke(v, m); continue; }
		if (m->req_id != req) { for (int i = 0; i < nf; i++) close(fds[i]); continue; }
		if (m->type == ZL_MSG_ERROR) {
			for (int i = 0; i < nf; i++) close(fds[i]);
			if (reason && rcap) snprintf(reason, rcap, "%s", m->reason);
			return m->code > 0 && m->code < 4096 ? -(int)m->code : -EPROTO;
		}
		if (m->type != want || (rfd ? nf != 1 : nf != 0)) { for (int i = 0; i < nf; i++) close(fds[i]); return -EPROTO; }
		if (rfd) *rfd = fds[0];
		return 0;
	}
}

int zl_cap_request(const char *sock, const char *node, uint32_t verbs, uint32_t rate_hz,
                   int *token_fd, struct zl_cap_grant *g, char *reason, size_t rcap)
{
	if (!sock || !node || !token_fd) return -EINVAL;
	if (reason && rcap) reason[0] = 0;
	int fd = cap_connect(sock);
	if (fd < 0) return fd;
	struct zl_msg_builder b; struct zl_msg m;
	zl_mb_init(&b, ZL_MSG_CAP_REQ, 1, 0);
	zl_mb_str(&b, ZL_T_NODE, node);
	zl_mb_u32(&b, ZL_T_VERBS, verbs ? verbs : (ZL_CAP_READ | ZL_CAP_STREAM));
	zl_mb_u32(&b, ZL_T_RATE_HZ, rate_hz);
	int tfd = -1;
	int e = rpc(fd, &b, NULL, 0, ZL_MSG_CAP_GRANT, &m, &tfd, reason, rcap, NULL);
	close(fd);
	if (e) return e;
	if (g) { g->token_id = m.token_id; g->verbs = m.verbs; g->max_rate_hz = m.rate_hz; g->expires_ms = m.expires_ms; }
	*token_fd = tfd;
	return 0;
}

int zl_cap_verifier_connect(const char *sock, struct zl_cap_verifier **out)
{
	int fd = cap_connect(sock);
	if (fd < 0) return fd;
	struct zl_cap_verifier *v = calloc(1, sizeof(*v));
	if (!v) { close(fd); return -ENOMEM; }
	v->fd = fd; v->req = 1;
	/* capd ne uid list se mana kiya ho to connection turant band hota hai: PING jaisa ek chhota check */
	struct pollfd pf = { fd, POLLIN, 0 };
	if (poll(&pf, 1, 50) == 1) {
		char c; if (recv(fd, &c, 1, MSG_PEEK | MSG_DONTWAIT) == 0) { close(fd); free(v); return -EACCES; }
	}
	*out = v;
	return 0;
}

int zl_cap_verify(struct zl_cap_verifier *v, int token_fd, uid_t uid, const char *node,
                  uint32_t verbs, uint32_t rate_hz, struct zl_cap_grant *g, char *reason, size_t rcap)
{
	if (!v || token_fd < 0 || !node) return -EPERM;
	if (v->dead) return -ECONNRESET;
	struct zl_msg_builder b; struct zl_msg m;
	zl_mb_init(&b, ZL_MSG_CAP_VERIFY, ++v->req, 1);
	zl_mb_u32(&b, ZL_T_UID, (uint32_t)uid);
	zl_mb_str(&b, ZL_T_NODE, node);
	zl_mb_u32(&b, ZL_T_VERBS, verbs);
	zl_mb_u32(&b, ZL_T_RATE_HZ, rate_hz);
	int e = rpc(v->fd, &b, &token_fd, 1, ZL_MSG_CAP_OK, &m, NULL, reason, rcap, v);
	if (!e && g) { g->token_id = m.token_id; g->verbs = m.verbs; g->max_rate_hz = m.rate_hz; g->expires_ms = m.expires_ms; }
	return e;
}

int zl_cap_verifier_next_revoke(struct zl_cap_verifier *v, uid_t *uid, char *node, size_t ncap)
{
	while (!v->nq && !v->dead) {
		struct pollfd pf = { v->fd, POLLIN, 0 };
		if (poll(&pf, 1, 0) != 1) break;
		uint8_t buf[ZL_MSG_MAX]; int fds[ZL_MSG_MAX_FDS], nf = 0;
		int got = zl_msg_recv(v->fd, buf, sizeof buf, fds, &nf);
		for (int i = 0; i < nf; i++) close(fds[i]);
		if (got == 0 || (got < 0 && got != -EAGAIN && got != -EINTR)) { v->dead = 1; break; }
		struct zl_msg m;
		if (got > 0 && !zl_msg_parse(buf, (size_t)got, &m) && m.type == ZL_MSG_CAP_REVOKE && m.req_id == 0) push_revoke(v, &m);
	}
	if (v->nq) {
		*uid = v->q[0].uid;
		snprintf(node, ncap, "%s", v->q[0].node);
		memmove(v->q, v->q + 1, sizeof(v->q[0]) * (size_t)(v->nq - 1));
		v->nq--;
		return 1;
	}
	return v->dead ? -ECONNRESET : 0;
}

int zl_cap_verifier_fd(const struct zl_cap_verifier *v) { return v->fd; }
void zl_cap_verifier_close(struct zl_cap_verifier *v) { if (v) { close(v->fd); free(v); } }

int zl_cap_revoke(const char *sock, uid_t uid, const char *node, int *count)
{
	int fd = cap_connect(sock);
	if (fd < 0) return fd;
	struct zl_msg_builder b; struct zl_msg m;
	zl_mb_init(&b, ZL_MSG_CAP_REVOKE, 1, 0);
	zl_mb_u32(&b, ZL_T_UID, (uint32_t)uid);
	if (node && node[0]) zl_mb_str(&b, ZL_T_NODE, node);
	int e = rpc(fd, &b, NULL, 0, ZL_MSG_CAP_REVOKE_ACK, &m, NULL, NULL, 0, NULL);
	close(fd);
	if (!e && count) *count = (int)m.code;
	return e;
}

int zl_cap_ring_authorize(void *ctx, const struct zl_peer *peer, const char *node, uint32_t rate_hz, int token_fd,
                          char *reason, size_t rcap)
{
	if (token_fd < 0) return -EPERM;
	return zl_cap_verify(ctx, token_fd, peer->uid, node, ZL_CAP_READ | ZL_CAP_STREAM, rate_hz, NULL, reason, rcap);
}
