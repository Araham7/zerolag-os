/* zl_ring_client.c: zl-ring control plane ka client (app ki taraf). API: ../include/zl_ring_ctl.h
 * Server pe bhi poora bharosa nahi: har reply validate, fds ki ginti aur roles check, aur
 * zl_ring_attach seals/size/geometry khud dekhta hai. Galti pe koi fd nahi bachta.
 */
#define _GNU_SOURCE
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

struct zl_ring_client {
	int fd;
	int timeout_ms;
	uint32_t next_req;
	struct zl_ring_event evq[8];         /* server ke EVENT jo request ke beech aaye */
	int nev;
	int dead;                            /* server ka EOF dikh gaya */
};

static void close_fds(int *fds, int n);

/* EVENT ko queue mein rakho (MOVED ke fds bhi). Queue bhari ho to sabse purana chhodo. */
static void queue_event(struct zl_ring_client *c, const struct zl_msg *m, int *fds, int nfds)
{
	struct zl_ring_event ev = { .kind = m->event_kind, .stream_id = m->stream_id, .data_fd = -1, .page_fd = -1,
	                            .slot_size = m->slot_size, .slot_count = m->slot_count };
	if (m->event_kind == ZL_EV_MOVED && nfds == 2 && m->n_fd_roles == 2) {
		for (int i = 0; i < 2; i++) {
			if (m->fd_role[i] == ZL_FD_DATA && ev.data_fd < 0) ev.data_fd = fds[i];
			else if (m->fd_role[i] == ZL_FD_READER_PAGE && ev.page_fd < 0) ev.page_fd = fds[i];
			else close(fds[i]);
		}
	} else close_fds(fds, nfds);
	if (c->nev == 8) {
		if (c->evq[0].data_fd >= 0) close(c->evq[0].data_fd);
		if (c->evq[0].page_fd >= 0) close(c->evq[0].page_fd);
		memmove(c->evq, c->evq + 1, sizeof(c->evq[0]) * 7);
		c->nev = 7;
	}
	c->evq[c->nev++] = ev;
}

static uint64_t now_ms(void)
{
	struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint64_t)ts.tv_sec * 1000 + (uint64_t)ts.tv_nsec / 1000000;
}

static void close_fds(int *fds, int n) { for (int i = 0; i < n; i++) close(fds[i]); }

/* request bhejo aur req_id wala jawab lao. EVENT beech mein aaye to yaad rakho.
   0 ya -errno; ERROR aaya to -code (reason copy). fds/nfds: jawab ke fds (caller ke). */
static int rpc(struct zl_ring_client *c, struct zl_msg_builder *b, const int *sfds, int snfds,
               uint8_t want, struct zl_msg *m, int *fds, int *nfds, char *reason, size_t rcap)
{
	uint32_t req;
	memcpy(&req, b->buf + offsetof(struct zl_msg_hdr, req_id), 4);
	long n = zl_mb_finish(b);
	if (n < 0) return (int)n;
	int e = zl_msg_send(c->fd, b->buf, (size_t)n, sfds, snfds, 0);
	if (e) return e;
	uint64_t dl = now_ms() + (uint64_t)c->timeout_ms;
	int tmpfds[ZL_MSG_MAX_FDS], tn = 0;
	if (!fds) { fds = tmpfds; nfds = &tn; }
	for (;;) {
		uint64_t now = now_ms();
		if (now >= dl) return -ETIMEDOUT;
		struct pollfd pf = { c->fd, POLLIN, 0 };
		int r = poll(&pf, 1, (int)(dl - now));
		if (r < 0 && errno == EINTR) continue;
		if (r <= 0) return r < 0 ? -errno : -ETIMEDOUT;
		uint8_t buf[ZL_MSG_MAX];
		int got = zl_msg_recv(c->fd, buf, sizeof buf, fds, nfds);
		if (got == 0) { c->dead = 1; return -ECONNRESET; }
		if (got < 0) return got;
		int pe = zl_msg_parse(buf, (size_t)got, m);
		if (pe || (int)m->n_fds != *nfds) { close_fds(fds, *nfds); *nfds = 0; return -EBADMSG; }
		if (m->type == ZL_MSG_EVENT && m->req_id == 0) {
			queue_event(c, m, fds, *nfds); *nfds = 0;
			continue;
		}
		if (m->req_id != req) { close_fds(fds, *nfds); *nfds = 0; continue; }   /* purane request ka der se aaya jawab */
		if (m->type == ZL_MSG_ERROR) {
			close_fds(fds, *nfds); *nfds = 0;
			if (reason && rcap) snprintf(reason, rcap, "%s", m->reason);
			int code = (int)m->code;
			return code > 0 && code < 4096 ? -code : -EPROTO;
		}
		if (m->type != want) { close_fds(fds, *nfds); *nfds = 0; return -EPROTO; }
		if (fds == tmpfds) { close_fds(fds, *nfds); *nfds = 0; }
		return 0;
	}
}

int zl_ring_client_connect(const char *path, const char *name, int timeout_ms, struct zl_ring_client **out)
{
	if (!path || !out) return -EINVAL;
	struct zl_ring_client *c = calloc(1, sizeof(*c));
	if (!c) return -ENOMEM;
	c->timeout_ms = timeout_ms > 0 ? timeout_ms : 500;
	c->next_req = 1;
	c->fd = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0);
	struct sockaddr_un a = { .sun_family = AF_UNIX };
	int e;
	if (c->fd < 0) { e = -errno; free(c); return e; }
	if (strlen(path) >= sizeof a.sun_path) { close(c->fd); free(c); return -ENAMETOOLONG; }
	snprintf(a.sun_path, sizeof a.sun_path, "%s", path);
	if (connect(c->fd, (struct sockaddr *)&a, sizeof a)) { e = -errno; close(c->fd); free(c); return e; }
	struct zl_msg_builder b;
	struct zl_msg m;
	zl_mb_init(&b, ZL_MSG_HELLO, c->next_req++, 0);
	zl_mb_u32(&b, ZL_T_PROTO_MIN, ZL_PROTO_VER);
	zl_mb_u32(&b, ZL_T_PROTO_MAX, ZL_PROTO_VER);
	zl_mb_str(&b, ZL_T_CLIENT_NAME, name && name[0] ? name : "zl-app");
	e = rpc(c, &b, NULL, 0, ZL_MSG_HELLO_ACK, &m, NULL, NULL, NULL, 0);
	if (!e && (!ZL_HAS(&m, ZL_T_PROTO) || m.proto != ZL_PROTO_VER)) e = -EPROTONOSUPPORT;
	if (e) { close(c->fd); free(c); return e; }
	*out = c;
	return 0;
}

static void send_close(struct zl_ring_client *c, uint64_t id)
{
	struct zl_msg_builder b; struct zl_msg m;
	zl_mb_init(&b, ZL_MSG_CLOSE, c->next_req++, 0);
	zl_mb_u64(&b, ZL_T_STREAM_ID, id);
	rpc(c, &b, NULL, 0, ZL_MSG_CLOSE_ACK, &m, NULL, NULL, NULL, 0);
}

int zl_ring_client_open(struct zl_ring_client *c, const char *node, const struct zl_open_opts *o,
                        struct zl_ring_reader **rd, struct zl_stream_info *info, char *reason, size_t rcap)
{
	static const struct zl_open_opts defo = { .cap_token_fd = -1 };
	if (!c || !node || !rd) return -EINVAL;
	if (!o) o = &defo;
	if (reason && rcap) reason[0] = 0;
	if (strlen(node) == 0 || strlen(node) > ZL_NAME_MAX) return -EINVAL;
	struct zl_msg_builder b;
	struct zl_msg m;
	int tok = o->cap_token_fd >= 0 ? 1 : 0;
	zl_mb_init(&b, ZL_MSG_OPEN, c->next_req++, (uint32_t)tok);
	zl_mb_str(&b, ZL_T_NODE, node);
	zl_mb_u32(&b, ZL_T_RATE_HZ, o->rate_hz);
	zl_mb_u32(&b, ZL_T_WAIT_MODE, o->wait_mode);
	if (o->history) zl_mb_u32(&b, ZL_T_HISTORY, o->history);
	if (tok) { uint32_t role = ZL_FD_CAP_TOKEN; zl_mb_u32list(&b, ZL_T_FD_ROLE, &role, 1); }
	int fds[ZL_MSG_MAX_FDS], nfds = 0;
	int e = rpc(c, &b, tok ? &o->cap_token_fd : NULL, tok, ZL_MSG_OPEN_ACK, &m, fds, &nfds, reason, rcap);
	if (e) return e;
	/* jawab ka check: 2 fds, roles DATA + READER_PAGE, zaroori tags */
	int dfd = -1, pfd = -1;
	if (nfds == 2 && m.n_fd_roles == 2 && ZL_HAS(&m, ZL_T_STREAM_ID)) {
		for (int i = 0; i < 2; i++) {
			if (m.fd_role[i] == ZL_FD_DATA && dfd < 0) dfd = fds[i];
			else if (m.fd_role[i] == ZL_FD_READER_PAGE && pfd < 0) pfd = fds[i];
		}
	}
	if (dfd < 0 || pfd < 0) {
		close_fds(fds, nfds);
		if (ZL_HAS(&m, ZL_T_STREAM_ID)) send_close(c, m.stream_id);
		return -EBADMSG;
	}
	struct zl_attach_opts ao = { .wait_mode = o->wait_mode, .spin_ns = o->spin_ns, .history = o->history,
	                             .expect_schema = o->expect_schema };
	struct zl_ring_reader *r = NULL;
	e = zl_ring_attach(dfd, pfd, &ao, &r);           /* seals, size, magic, version, geometry */
	close(dfd); close(pfd);                           /* attach ne apni copies (dup) rakh li */
	if (!e && ((m.have >> ZL_T_SLOT_SIZE & 1) && m.slot_size != r->slot_size)) e = -EBADMSG;   /* reply aur memfd alag */
	if (e) {
		if (r) zl_ring_detach(r);
		send_close(c, m.stream_id);
		return e;
	}
	zl_mb_init(&b, ZL_MSG_START, c->next_req++, 0);
	zl_mb_u64(&b, ZL_T_STREAM_ID, m.stream_id);
	struct zl_msg m2;
	e = rpc(c, &b, NULL, 0, ZL_MSG_START_ACK, &m2, NULL, NULL, reason, rcap);
	if (e) { zl_ring_detach(r); send_close(c, m.stream_id); return e; }
	if (info) {
		info->stream_id = m.stream_id; info->schema_hash = m.schema_hash;
		info->reader_idx = m.reader_idx; info->slot_size = m.slot_size; info->slot_count = m.slot_count;
		info->policy = m.policy; info->rate_hz = m.rate_hz; info->sample_format = m.sample_format;
		info->clock_id = m.clock_id;
	}
	*rd = r;
	return 0;
}

int zl_ring_client_close_stream(struct zl_ring_client *c, uint64_t stream_id, struct zl_ring_reader *rd)
{
	struct zl_msg_builder b; struct zl_msg m;
	zl_mb_init(&b, ZL_MSG_CLOSE, c->next_req++, 0);
	zl_mb_u64(&b, ZL_T_STREAM_ID, stream_id);
	int e = rpc(c, &b, NULL, 0, ZL_MSG_CLOSE_ACK, &m, NULL, NULL, NULL, 0);
	if (rd) zl_ring_detach(rd);
	return e;
}

int zl_ring_client_stats(struct zl_ring_client *c, uint64_t stream_id, struct zl_ring_stats *st)
{
	struct zl_msg_builder b; struct zl_msg m;
	zl_mb_init(&b, ZL_MSG_STATS_REQ, c->next_req++, 0);
	zl_mb_u64(&b, ZL_T_STREAM_ID, stream_id);
	int e = rpc(c, &b, NULL, 0, ZL_MSG_STATS, &m, NULL, NULL, NULL, 0);
	if (e) return e;
	memset(st, 0, sizeof *st);
	st->head = m.head; st->dropped = m.dropped; st->wakes = m.wakes; st->lost = m.lost; st->pops = m.pops;
	return 0;
}

int zl_ring_client_ping(struct zl_ring_client *c)
{
	struct zl_msg_builder b; struct zl_msg m;
	zl_mb_init(&b, ZL_MSG_PING, c->next_req++, 0);
	return rpc(c, &b, NULL, 0, ZL_MSG_PONG, &m, NULL, NULL, NULL, 0);
}

int zl_ring_client_next_event(struct zl_ring_client *c, struct zl_ring_event *ev)
{
	while (!c->nev && !c->dead) {
		struct pollfd pf = { c->fd, POLLIN, 0 };
		if (poll(&pf, 1, 0) != 1) break;
		uint8_t buf[ZL_MSG_MAX]; int fds[ZL_MSG_MAX_FDS], n = 0;
		int got = zl_msg_recv(c->fd, buf, sizeof buf, fds, &n);
		if (got == 0 || (got < 0 && got != -EAGAIN && got != -EINTR)) { c->dead = 1; break; }
		if (got < 0) break;
		struct zl_msg m;
		if (!zl_msg_parse(buf, (size_t)got, &m) && m.type == ZL_MSG_EVENT && (int)m.n_fds == n) queue_event(c, &m, fds, n);
		else close_fds(fds, n);                 /* bina maange jawab ya kachra: chhodo */
	}
	if (c->nev) {
		*ev = c->evq[0];
		memmove(c->evq, c->evq + 1, sizeof(c->evq[0]) * (size_t)(c->nev - 1));
		c->nev--;
		return 1;
	}
	return c->dead ? -ECONNRESET : 0;
}

int zl_ring_client_poll_event(struct zl_ring_client *c, uint64_t *stream_id, uint32_t *kind)
{
	struct zl_ring_event ev;
	int r = zl_ring_client_next_event(c, &ev);
	if (r != 1) return 0;
	if (ev.data_fd >= 0) close(ev.data_fd);
	if (ev.page_fd >= 0) close(ev.page_fd);
	if (stream_id) *stream_id = ev.stream_id;
	if (kind) *kind = ev.kind;
	return 1;
}

int zl_ring_client_fd(const struct zl_ring_client *c) { return c->fd; }

void zl_ring_client_destroy(struct zl_ring_client *c)
{
	if (!c) return;
	for (int i = 0; i < c->nev; i++) {
		if (c->evq[i].data_fd >= 0) close(c->evq[i].data_fd);
		if (c->evq[i].page_fd >= 0) close(c->evq[i].page_fd);
	}
	close(c->fd);
	free(c);
}
