/* zl_ring_server.c: zl-ring control plane ka server (broker). API: ../include/zl_ring_ctl.h
 *
 * Har client ka bharosa nahi: har message parse + validate, fds ginti milani, kharab message pe
 * ERROR aur connection band, reply bhejte waqt kabhi block nahi (MSG_DONTWAIT; client padh nahi raha
 * to band), HELLO timeout, client limit, process mara to (pidfd / EOF) uske readers turant free.
 */
#define _GNU_SOURCE
#include "zl_ring_ctl.h"
#include "zl_ring_proto.h"
#include <errno.h>
#include <poll.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>

#ifndef SO_PEERPIDFD
#define SO_PEERPIDFD 77
#endif
#define ZL_CTL_HARD_CLIENTS 256

struct node {
	int used;
	char name[ZL_NAME_MAX + 1];
	struct zl_ring *ring;
	uint32_t rate_hz, readers;
	struct zl_node_policy pol;
};

struct stream { int used, started; uint64_t id; int node; uint32_t idx; struct zl_ring *ring; };

struct client {
	int fd, pidfd, hello;
	struct zl_peer peer;
	uint64_t t_accept_ms;
	char name[ZL_NAME_MAX + 1];
	struct stream st[ZL_CTL_MAX_STREAMS];
};

struct zl_ring_server {
	int lfd;
	char path[108], name[ZL_NAME_MAX + 1];
	uint32_t max_clients, hello_ms;
	zl_authorize_fn authorize; void *auth_ctx;
	zl_select_ring_fn select_ring; void *select_ctx;
	struct node nodes[ZL_CTL_MAX_NODES];
	struct client *cl;          /* max_clients entries, fd -1 = khaali */
	uint64_t next_stream;
	struct zl_ring_server_stats stats;
};

static uint64_t now_ms(void)
{
	struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint64_t)ts.tv_sec * 1000 + (uint64_t)ts.tv_nsec / 1000000;
}

static int node_name_ok(const char *n)
{
	size_t l = strlen(n);
	if (l < 2 || l > ZL_NAME_MAX || n[0] != '/') return 0;
	for (size_t i = 0; i < l; i++) if (n[i] < 0x21 || n[i] > 0x7e) return 0;
	return 1;
}

int zl_ring_server_create(const struct zl_ring_server_opts *o, struct zl_ring_server **out)
{
	if (!o || !o->path || !out || strlen(o->path) >= sizeof(((struct sockaddr_un *)0)->sun_path)) return -EINVAL;
	struct zl_ring_server *s = calloc(1, sizeof(*s));
	if (!s) return -ENOMEM;
	s->max_clients = o->max_clients ? o->max_clients : ZL_CTL_DEFAULT_CLIENTS;
	if (s->max_clients > ZL_CTL_HARD_CLIENTS) s->max_clients = ZL_CTL_HARD_CLIENTS;
	s->hello_ms = o->hello_timeout_ms ? o->hello_timeout_ms : ZL_CTL_DEFAULT_HELLO_MS;
	s->authorize = o->authorize; s->auth_ctx = o->auth_ctx;
	s->select_ring = o->select_ring; s->select_ctx = o->select_ctx;
	snprintf(s->path, sizeof s->path, "%s", o->path);
	snprintf(s->name, sizeof s->name, "%s", o->name && o->name[0] ? o->name : "zl-ring");
	s->cl = calloc(s->max_clients, sizeof(struct client));
	if (!s->cl) { free(s); return -ENOMEM; }
	for (uint32_t i = 0; i < s->max_clients; i++) s->cl[i].fd = s->cl[i].pidfd = -1;
	s->next_stream = 1;
	int e;
	s->lfd = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
	if (s->lfd < 0) { e = -errno; goto fail; }
	struct sockaddr_un a = { .sun_family = AF_UNIX };
	snprintf(a.sun_path, sizeof a.sun_path, "%s", s->path);
	unlink(s->path);
	if (bind(s->lfd, (struct sockaddr *)&a, sizeof a) || chmod(s->path, o->mode ? o->mode : 0666) || listen(s->lfd, 32)) {
		e = -errno; close(s->lfd); goto fail;
	}
	*out = s;
	return 0;
fail:
	free(s->cl); free(s);
	return e;
}

int zl_ring_server_add_node(struct zl_ring_server *s, const char *node, struct zl_ring *ring,
                            uint32_t rate_hz, const struct zl_node_policy *pol)
{
	if (!s || !node || !ring || !pol || !node_name_ok(node)) return -EINVAL;
	if (pol->n_uid > 8 || pol->n_gid > 8) return -EINVAL;
	int freei = -1;
	for (int i = 0; i < ZL_CTL_MAX_NODES; i++) {
		if (s->nodes[i].used && !strcmp(s->nodes[i].name, node)) return -EEXIST;
		if (!s->nodes[i].used && freei < 0) freei = i;
	}
	if (freei < 0) return -ENOSPC;
	struct node *n = &s->nodes[freei];
	memset(n, 0, sizeof *n);
	n->used = 1; n->ring = ring; n->rate_hz = rate_hz; n->pol = *pol;
	if (!n->pol.max_readers || n->pol.max_readers > ZL_MAX_READERS) n->pol.max_readers = ZL_MAX_READERS;
	snprintf(n->name, sizeof n->name, "%s", node);
	return 0;
}

static int find_node(const struct zl_ring_server *s, const char *name)
{
	for (int i = 0; i < ZL_CTL_MAX_NODES; i++) if (s->nodes[i].used && !strcmp(s->nodes[i].name, name)) return i;
	return -1;
}

int zl_ring_server_node_readers(const struct zl_ring_server *s, const char *node)
{
	int i = find_node(s, node);
	return i < 0 ? -ENOENT : (int)s->nodes[i].readers;
}

void zl_ring_server_get_stats(const struct zl_ring_server *s, struct zl_ring_server_stats *st)
{
	*st = s->stats;
	st->clients = st->streams = 0;
	for (uint32_t i = 0; i < s->max_clients; i++) {
		if (s->cl[i].fd < 0) continue;
		st->clients++;
		for (int k = 0; k < ZL_CTL_MAX_STREAMS; k++) st->streams += s->cl[i].st[k].used;
	}
}

/* ---------------- replies ---------------- */

static void drop_client(struct zl_ring_server *s, struct client *c);

/* 0 = bheja; -1 = client band kar diya (padh nahi raha ya socket toota) */
static int send_msg(struct zl_ring_server *s, struct client *c, struct zl_msg_builder *b, const int *fds, int nfds)
{
	long n = zl_mb_finish(b);
	if (n < 0) { drop_client(s, c); return -1; }
	if (zl_msg_send(c->fd, b->buf, (size_t)n, fds, nfds, 1)) { s->stats.dropped++; drop_client(s, c); return -1; }
	return 0;
}

static int send_error(struct zl_ring_server *s, struct client *c, uint32_t req, int code, const char *fmt, ...)
{
	char reason[ZL_REASON_MAX + 1];
	va_list ap; va_start(ap, fmt); vsnprintf(reason, sizeof reason, fmt, ap); va_end(ap);
	struct zl_msg_builder b;
	zl_mb_init(&b, ZL_MSG_ERROR, req, 0);
	zl_mb_u32(&b, ZL_T_CODE, (uint32_t)code);
	if (reason[0]) zl_mb_str(&b, ZL_T_REASON, reason);
	return send_msg(s, c, &b, NULL, 0);
}

static void free_stream(struct zl_ring_server *s, struct stream *st)
{
	if (!st->used) return;
	struct node *n = &s->nodes[st->node];
	if (n->used && st->ring) { zl_ring_reader_free(st->ring, st->idx); n->readers--; }
	memset(st, 0, sizeof *st);
}

static void drop_client(struct zl_ring_server *s, struct client *c)
{
	if (c->fd < 0) return;
	for (int k = 0; k < ZL_CTL_MAX_STREAMS; k++) free_stream(s, &c->st[k]);
	close(c->fd);
	if (c->pidfd >= 0) close(c->pidfd);
	memset(c, 0, sizeof *c);
	c->fd = c->pidfd = -1;
}

static struct stream *find_stream(struct client *c, uint64_t id)
{
	for (int k = 0; k < ZL_CTL_MAX_STREAMS; k++) if (c->st[k].used && c->st[k].id == id) return &c->st[k];
	return NULL;
}

int zl_ring_server_replace_node(struct zl_ring_server *s, const char *node, struct zl_ring *new_ring, uint32_t rate_hz)
{
	int ni = find_node(s, node);
	if (ni < 0) return -ENOENT;
	if (!new_ring) return -EINVAL;
	struct node *n = &s->nodes[ni];
	struct zl_ring *old = n->ring;
	n->ring = new_ring;                      /* naye OPEN ab naye ring pe */
	if (rate_hz) n->rate_hz = rate_hz;
	const struct zl_ring_hdr *h = new_ring->hdr;
	for (uint32_t i = 0; i < s->max_clients; i++) {
		struct client *c = &s->cl[i];
		for (int k = 0; c->fd >= 0 && k < ZL_CTL_MAX_STREAMS; k++) {
			struct stream *st = &c->st[k];
			if (!st->used || st->node != ni) continue;
			zl_ring_reader_free(st->ring ? st->ring : old, st->idx);   /* purane ring ka reader page */
			int pfd; uint32_t idx;
			struct zl_msg_builder b;
			if (zl_ring_reader_alloc(new_ring, n->pol.reliable ? ZL_RD_RELIABLE : 0, &pfd, &idx)) {
				uint64_t id = st->id;
				memset(st, 0, sizeof *st); n->readers--;
				zl_mb_init(&b, ZL_MSG_EVENT, 0, 0);
				zl_mb_u64(&b, ZL_T_STREAM_ID, id);
				zl_mb_u32(&b, ZL_T_EVENT_KIND, ZL_EV_CLOSED);
				if (send_msg(s, c, &b, NULL, 0)) break;
				continue;
			}
			st->idx = idx; st->started = 1; st->ring = new_ring;
			zl_ring_reader_activate(new_ring, idx);   /* naya ring: tail 0 hi sahi hai */
			zl_mb_init(&b, ZL_MSG_EVENT, 0, 2);
			zl_mb_u64(&b, ZL_T_STREAM_ID, st->id);
			zl_mb_u32(&b, ZL_T_EVENT_KIND, ZL_EV_MOVED);
			zl_mb_u32(&b, ZL_T_SLOT_SIZE, h->slot_size);
			zl_mb_u32(&b, ZL_T_SLOT_COUNT, h->slot_count);
			uint32_t roles[2] = { ZL_FD_DATA, ZL_FD_READER_PAGE };
			zl_mb_u32list(&b, ZL_T_FD_ROLE, roles, 2);
			int fds[2] = { zl_ring_data_fd(new_ring), pfd };
			if (send_msg(s, c, &b, fds, 2)) break;   /* client band: drop_client ne naya reader bhi free kiya */
		}
	}
	return 0;
}

int zl_ring_server_revoke(struct zl_ring_server *s, uid_t uid, const char *node)
{
	int n = 0;
	for (uint32_t i = 0; i < s->max_clients; i++) {
		struct client *c = &s->cl[i];
		if (c->fd < 0 || c->peer.uid != uid) continue;
		for (int k = 0; c->fd >= 0 && k < ZL_CTL_MAX_STREAMS; k++) {
			struct stream *st = &c->st[k];
			if (!st->used || (node && node[0] && strcmp(s->nodes[st->node].name, node))) continue;
			uint64_t id = st->id;
			free_stream(s, st); n++;
			struct zl_msg_builder b;
			zl_mb_init(&b, ZL_MSG_EVENT, 0, 0);
			zl_mb_u64(&b, ZL_T_STREAM_ID, id);
			zl_mb_u32(&b, ZL_T_EVENT_KIND, ZL_EV_REVOKED);
			if (send_msg(s, c, &b, NULL, 0)) break;
		}
	}
	return n;
}

int zl_ring_server_remove_node(struct zl_ring_server *s, const char *node)
{
	int ni = find_node(s, node);
	if (ni < 0) return -ENOENT;
	for (uint32_t i = 0; i < s->max_clients; i++) {
		struct client *c = &s->cl[i];
		for (int k = 0; c->fd >= 0 && k < ZL_CTL_MAX_STREAMS; k++) {
			struct stream *st = &c->st[k];
			if (!st->used || st->node != ni) continue;
			uint64_t id = st->id;
			free_stream(s, st);
			struct zl_msg_builder b;
			zl_mb_init(&b, ZL_MSG_EVENT, 0, 0);
			zl_mb_u64(&b, ZL_T_STREAM_ID, id);
			zl_mb_u32(&b, ZL_T_EVENT_KIND, ZL_EV_CLOSED);
			if (send_msg(s, c, &b, NULL, 0)) break;   /* client band ho gaya */
		}
	}
	s->nodes[ni].used = 0;
	return 0;
}

/* ---------------- message handlers ---------------- */

static int allowed(const struct zl_node_policy *p, const struct zl_peer *peer)
{
	if (p->any) return 1;
	for (uint32_t i = 0; i < p->n_uid; i++) if (p->uid[i] == peer->uid) return 1;
	for (uint32_t i = 0; i < p->n_gid; i++) if (p->gid[i] == peer->gid) return 1;
	return 0;
}

static void on_open(struct zl_ring_server *s, struct client *c, const struct zl_msg *m, int token_fd)
{
	uint32_t rq = m->req_id;
	s->stats.opens++;
	if (!ZL_HAS(m, ZL_T_NODE) || !ZL_HAS(m, ZL_T_RATE_HZ) || !ZL_HAS(m, ZL_T_WAIT_MODE)) {
		s->stats.open_errors++; send_error(s, c, rq, EINVAL, "OPEN mein NODE, RATE_HZ, WAIT_MODE chahiye"); return;
	}
	int ni = find_node(s, m->node);
	if (ni < 0) { s->stats.open_errors++; send_error(s, c, rq, ENOENT, "node %s nahi hai", m->node); return; }
	struct node *n = &s->nodes[ni];
	if (!allowed(&n->pol, &c->peer)) {
		s->stats.open_errors++;
		send_error(s, c, rq, EPERM, "uid %u ko %s ki ijazat nahi", (unsigned)c->peer.uid, n->name); return;
	}
	if (n->pol.require_token && token_fd < 0) {
		s->stats.open_errors++; send_error(s, c, rq, EPERM, "%s ke liye ijazat ka token chahiye", n->name); return;
	}
	if (s->authorize && (token_fd >= 0 || n->pol.require_token)) {
		char why[ZL_REASON_MAX + 1] = "";
		int e = s->authorize(s->auth_ctx, &c->peer, n->name, m->rate_hz ? m->rate_hz : n->rate_hz, token_fd, why, sizeof why);
		if (e) {
			s->stats.open_errors++;
			int code = -e > 0 ? -e : EPERM;
			send_error(s, c, rq, code, "%s", why[0] ? why : "token se ijazat nahi mili");
			return;
		}
	}
	uint32_t rate = m->rate_hz ? m->rate_hz : n->rate_hz;
	if (m->rate_hz > n->rate_hz) {
		s->stats.open_errors++;
		send_error(s, c, rq, ERANGE, "%s ka rate %u Hz hai, %u Hz nahi mil sakta", n->name, n->rate_hz, m->rate_hz); return;
	}
	if (m->wait_mode > ZL_WAIT_HYBRID) { s->stats.open_errors++; send_error(s, c, rq, EINVAL, "wait_mode %u galat", m->wait_mode); return; }
	struct stream *st = NULL;
	for (int k = 0; k < ZL_CTL_MAX_STREAMS; k++) if (!c->st[k].used) { st = &c->st[k]; break; }
	if (!st) { s->stats.open_errors++; send_error(s, c, rq, EMFILE, "ek client ke %d stream se zyada nahi", ZL_CTL_MAX_STREAMS); return; }
	if (n->readers >= n->pol.max_readers) {
		s->stats.open_errors++; send_error(s, c, rq, EBUSY, "%s ke %u readers bhar gaye", n->name, n->pol.max_readers); return;
	}
	struct zl_ring *ring = n->ring;
	if (s->select_ring) {                    /* rate ke hisaab se ring (jaise zl-hwd ka decimation) */
		uint32_t got = rate;
		ring = s->select_ring(s->select_ctx, n->name, rate, &got);
		if (!ring) { s->stats.open_errors++; send_error(s, c, rq, ERANGE, "%s pe %u Hz ka ring nahi bana", n->name, rate); return; }
		rate = got;
	}
	int pfd; uint32_t idx;
	int e = zl_ring_reader_alloc(ring, n->pol.reliable ? ZL_RD_RELIABLE : 0, &pfd, &idx);
	if (e) { s->stats.open_errors++; send_error(s, c, rq, e == -ENOSPC ? EBUSY : -e, "reader page nahi bana"); return; }
	st->used = 1; st->started = 0; st->id = s->next_stream++; st->node = ni; st->idx = idx; st->ring = ring;
	n->readers++;

	const struct zl_ring_hdr *h = ring->hdr;
	struct zl_msg_builder b;
	zl_mb_init(&b, ZL_MSG_OPEN_ACK, rq, 2);
	zl_mb_u64(&b, ZL_T_STREAM_ID, st->id);
	zl_mb_u32(&b, ZL_T_READER_IDX, idx);
	zl_mb_u32(&b, ZL_T_SLOT_SIZE, h->slot_size);
	zl_mb_u32(&b, ZL_T_SLOT_COUNT, h->slot_count);
	zl_mb_u32(&b, ZL_T_POLICY, h->policy);
	zl_mb_u32(&b, ZL_T_RATE_HZ, rate);
	zl_mb_u32(&b, ZL_T_SAMPLE_FORMAT, h->sample_format);
	zl_mb_u32(&b, ZL_T_CLOCK_ID, h->clock_id);
	zl_mb_u64(&b, ZL_T_SCHEMA_HASH, h->schema_hash);
	uint32_t roles[2] = { ZL_FD_DATA, ZL_FD_READER_PAGE };
	zl_mb_u32list(&b, ZL_T_FD_ROLE, roles, 2);
	int fds[2] = { zl_ring_data_fd(ring), pfd };
	send_msg(s, c, &b, fds, 2);
}

static void on_message(struct zl_ring_server *s, struct client *c)
{
	uint8_t buf[ZL_MSG_MAX];
	int fds[ZL_MSG_MAX_FDS], nfds = 0;
	int r = zl_msg_recv(c->fd, buf, sizeof buf, fds, &nfds);
	if (r == -EAGAIN) return;
	if (r <= 0) {                                     /* EOF, ya message bahut bada / fds kate (-EMSGSIZE) */
		if (r == -EMSGSIZE) s->stats.bad_msgs++;
		drop_client(s, c);
		return;
	}
	struct zl_msg m;
	int e = zl_msg_parse(buf, (size_t)r, &m);
	int token_fd = -1;
	if (!e && (int)m.n_fds != nfds) e = -EBADMSG;     /* header ki fd ginti aur aaye fds alag */
	if (!e && m.type == ZL_MSG_OPEN && nfds) {
		/* OPEN ke saath sirf ek fd: cap token (FD_ROLE mein ZL_FD_CAP_TOKEN) */
		if (nfds == 1 && m.n_fd_roles == 1 && m.fd_role[0] == ZL_FD_CAP_TOKEN) { token_fd = fds[0]; nfds = 0; }
		else e = -EBADMSG;
	}
	for (int i = 0; i < nfds; i++) close(fds[i]);     /* aur koi fd humein nahi chahiye */
	if (e) {
		s->stats.bad_msgs++;
		uint32_t rq = 0;
		if ((size_t)r >= sizeof(struct zl_msg_hdr)) memcpy(&rq, buf + offsetof(struct zl_msg_hdr, req_id), 4);
		if (e == -ENOTSUP) {                           /* anjaan zaroori tag ya message type: connection chalta rahe */
			send_error(s, c, rq, ENOTSUP, m.unknown_required ? "anjaan zaroori tag %u" : "anjaan message type",
			           (unsigned)m.unknown_required);
		} else if (!send_error(s, c, rq, -e, e == -EPROTONOSUPPORT ? "protocol version %u chahiye" : "kharab message",
		                       ZL_PROTO_VER)) {
			drop_client(s, c);                         /* kharab message: aage bharosa nahi */
		}
		if (token_fd >= 0) close(token_fd);
		return;
	}
	if (!c->hello && m.type != ZL_MSG_HELLO) {
		if (!send_error(s, c, m.req_id, EPROTO, "pehle HELLO bhejo")) drop_client(s, c);
		if (token_fd >= 0) close(token_fd);
		return;
	}
	struct zl_msg_builder b;
	struct stream *st;
	switch (m.type) {
	case ZL_MSG_HELLO:
		if (c->hello) { send_error(s, c, m.req_id, EPROTO, "HELLO do baar"); break; }
		if (!ZL_HAS(&m, ZL_T_PROTO_MIN) || !ZL_HAS(&m, ZL_T_PROTO_MAX) || !ZL_HAS(&m, ZL_T_CLIENT_NAME)) {
			if (!send_error(s, c, m.req_id, EINVAL, "HELLO mein PROTO_MIN, PROTO_MAX, CLIENT_NAME chahiye")) drop_client(s, c);
			break;
		}
		if (m.proto_min > ZL_PROTO_VER || m.proto_max < ZL_PROTO_VER) {
			if (!send_error(s, c, m.req_id, EPROTONOSUPPORT, "server sirf protocol %u bolta hai", ZL_PROTO_VER)) drop_client(s, c);
			break;
		}
		c->hello = 1;
		snprintf(c->name, sizeof c->name, "%s", m.client_name);
		zl_mb_init(&b, ZL_MSG_HELLO_ACK, m.req_id, 0);
		zl_mb_u32(&b, ZL_T_PROTO, ZL_PROTO_VER);
		zl_mb_str(&b, ZL_T_SERVER_NAME, s->name);
		zl_mb_u32(&b, ZL_T_FEATURES, 0);
		send_msg(s, c, &b, NULL, 0);
		break;
	case ZL_MSG_OPEN:
		on_open(s, c, &m, token_fd);
		break;
	case ZL_MSG_START:
		if (!ZL_HAS(&m, ZL_T_STREAM_ID) || !(st = find_stream(c, m.stream_id))) { send_error(s, c, m.req_id, ENOENT, "stream nahi"); break; }
		if (st->started) { send_error(s, c, m.req_id, EALREADY, "stream pehle se chalu"); break; }
		zl_ring_reader_activate(st->ring, st->idx);
		st->started = 1;
		zl_mb_init(&b, ZL_MSG_START_ACK, m.req_id, 0);
		zl_mb_u64(&b, ZL_T_STREAM_ID, st->id);
		send_msg(s, c, &b, NULL, 0);
		break;
	case ZL_MSG_CLOSE:
		if (!ZL_HAS(&m, ZL_T_STREAM_ID) || !(st = find_stream(c, m.stream_id))) { send_error(s, c, m.req_id, ENOENT, "stream nahi"); break; }
		free_stream(s, st);
		zl_mb_init(&b, ZL_MSG_CLOSE_ACK, m.req_id, 0);
		zl_mb_u64(&b, ZL_T_STREAM_ID, m.stream_id);
		send_msg(s, c, &b, NULL, 0);
		break;
	case ZL_MSG_STATS_REQ: {
		if (!ZL_HAS(&m, ZL_T_STREAM_ID) || !(st = find_stream(c, m.stream_id))) { send_error(s, c, m.req_id, ENOENT, "stream nahi"); break; }
		struct zl_ring *ring = st->ring;
		const struct zl_reader_page *pg = ring->rpage[st->idx];
		zl_mb_init(&b, ZL_MSG_STATS, m.req_id, 0);
		zl_mb_u64(&b, ZL_T_STREAM_ID, st->id);
		zl_mb_u64(&b, ZL_T_HEAD, atomic_load_explicit(&ring->hdr->head, memory_order_acquire));
		zl_mb_u64(&b, ZL_T_DROPPED, atomic_load_explicit(&ring->hdr->dropped, memory_order_relaxed));
		zl_mb_u64(&b, ZL_T_WAKES, atomic_load_explicit(&ring->hdr->wakes, memory_order_relaxed));
		zl_mb_u64(&b, ZL_T_LOST, atomic_load_explicit(&pg->lost, memory_order_relaxed));
		zl_mb_u64(&b, ZL_T_POPS, atomic_load_explicit(&pg->pops, memory_order_relaxed));
		send_msg(s, c, &b, NULL, 0);
		break;
	}
	case ZL_MSG_PING:
		zl_mb_init(&b, ZL_MSG_PONG, m.req_id, 0);
		send_msg(s, c, &b, NULL, 0);
		break;
	default:                                           /* server wale message client se: galat */
		send_error(s, c, m.req_id, EPROTO, "%s client nahi bhej sakta", zl_msg_type_name(m.type));
		break;
	}
	if (token_fd >= 0) close(token_fd);
}

static void on_accept(struct zl_ring_server *s)
{
	for (;;) {
		int fd = accept4(s->lfd, NULL, NULL, SOCK_CLOEXEC | SOCK_NONBLOCK);
		if (fd < 0) return;
		struct client *c = NULL;
		for (uint32_t i = 0; i < s->max_clients; i++) if (s->cl[i].fd < 0) { c = &s->cl[i]; break; }
		struct ucred uc; socklen_t l = sizeof uc;
		if (!c || getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &uc, &l)) { s->stats.rejected_full++; close(fd); continue; }
		memset(c, 0, sizeof *c);
		c->fd = fd;
		c->peer.uid = uc.uid; c->peer.gid = uc.gid; c->peer.pid = uc.pid;
		int pfd = -1; l = sizeof pfd;
		c->pidfd = getsockopt(fd, SOL_SOCKET, SO_PEERPIDFD, &pfd, &l) ? -1 : pfd;   /* Linux 6.5+ */
		c->t_accept_ms = now_ms();
		s->stats.accepted++;
	}
}

int zl_ring_server_run_once(struct zl_ring_server *s, int timeout_ms)
{
	struct pollfd pf[1 + 2 * ZL_CTL_HARD_CLIENTS];
	int who[1 + 2 * ZL_CTL_HARD_CLIENTS];
	int n = 0;
	pf[n].fd = s->lfd; pf[n].events = POLLIN; who[n++] = -1;
	uint64_t now = now_ms(), soonest = 0;
	for (uint32_t i = 0; i < s->max_clients; i++) {
		struct client *c = &s->cl[i];
		if (c->fd < 0) continue;
		if (!c->hello) {
			uint64_t dl = c->t_accept_ms + s->hello_ms;
			if (now >= dl) { s->stats.dropped++; drop_client(s, c); continue; }   /* chup baitha client */
			if (!soonest || dl < soonest) soonest = dl;
		}
		pf[n].fd = c->fd; pf[n].events = POLLIN; who[n++] = (int)i;
		if (c->pidfd >= 0) { pf[n].fd = c->pidfd; pf[n].events = POLLIN; who[n++] = -2 - (int)i; }
	}
	if (soonest) {
		int t = (int)(soonest - now) + 1;
		if (timeout_ms < 0 || t < timeout_ms) timeout_ms = t;
	}
	int r = poll(pf, n, timeout_ms);
	if (r < 0) return errno == EINTR ? 0 : -errno;
	for (int k = 0; k < n; k++) {
		if (!pf[k].revents) continue;
		if (who[k] == -1) { on_accept(s); continue; }
		int ci = who[k] >= 0 ? who[k] : -2 - who[k];
		struct client *c = &s->cl[ci];
		if (c->fd < 0 || (who[k] >= 0 && c->fd != pf[k].fd)) continue;   /* isi loop mein band ho chuka */
		if (who[k] < -1) { if (c->pidfd == pf[k].fd) { s->stats.dropped++; drop_client(s, c); } continue; }   /* process mara */
		if (pf[k].revents & POLLIN) on_message(s, c);
		else if (pf[k].revents & (POLLHUP | POLLERR | POLLNVAL)) drop_client(s, c);
	}
	return 0;
}

void zl_ring_server_destroy(struct zl_ring_server *s)
{
	if (!s) return;
	for (uint32_t i = 0; i < s->max_clients; i++) drop_client(s, &s->cl[i]);
	close(s->lfd);
	unlink(s->path);
	free(s->cl);
	free(s);
}
