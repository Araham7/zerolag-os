/* zl_ring_stream.c: zl_stream: crash ke baad khud wapas judne wala reader. API: ../include/zl_ring_ctl.h */
#define _GNU_SOURCE
#include "zl_ring_hot.h"
#include "zl_ring_ctl.h"
#include <stdio.h>
#include <stdlib.h>

struct zl_stream {
	char path[108], node[64], name[64];
	struct zl_stream_opts o;
	struct zl_ring_client *c;
	struct zl_ring_reader *rd;
	uint64_t stream_id;
	int disc_next;           /* agle sample pe ZL_F_DISCONT */
	int fatal;               /* 0, ya -EPIPE / -ENOTCONN / -EPERM: aage kuch nahi */
	uint64_t last_check_ns;
	struct zl_stream_stats st;
};

static void sleep_ms(uint32_t ms) { struct timespec ts = { ms / 1000, (long)(ms % 1000) * 1000000L }; nanosleep(&ts, NULL); }

static int try_open(struct zl_stream *s)
{
	struct zl_ring_client *c;
	int e = zl_ring_client_connect(s->path, s->name, 500, &c);
	if (e) return e;
	struct zl_stream_info info;
	struct zl_ring_reader *rd;
	e = zl_ring_client_open(c, s->node, &s->o.open, &rd, &info, NULL, 0);
	if (e) { zl_ring_client_destroy(c); return e; }
	s->c = c; s->rd = rd; s->stream_id = info.stream_id;
	return 0;
}

/* server gaya: purana sab chhodo, backoff ke saath dobara judo */
static int reconnect(struct zl_stream *s)
{
	if (s->rd) { zl_ring_detach(s->rd); s->rd = NULL; }
	if (s->c) { zl_ring_client_destroy(s->c); s->c = NULL; }
	uint64_t t0 = zl_now_ns(), budget = (uint64_t)s->o.retry_ms * 1000000ull;
	uint32_t back = 10;
	for (;;) {
		int e = try_open(s);
		if (!e) { s->st.reconnects++; s->disc_next = 1; return 0; }
		if (e == -EPERM) { s->fatal = -EPERM; return s->fatal; }   /* naye server ne ijazat nahi di */
		if (zl_now_ns() - t0 >= budget) { s->fatal = -ENOTCONN; return s->fatal; }
		sleep_ms(back);
		if (back < 200) back *= 2;
	}
}

/* 1 = ring badla (move/reconnect), 0 = kuch nahi, <0 = fatal */
static int handle_events(struct zl_stream *s)
{
	s->last_check_ns = zl_now_ns();
	int changed = 0;
	struct zl_ring_event ev;
	int r;
	while ((r = zl_ring_client_next_event(s->c, &ev)) == 1) {
		if (ev.stream_id != s->stream_id) {
			if (ev.data_fd >= 0) close(ev.data_fd);
			if (ev.page_fd >= 0) close(ev.page_fd);
			continue;
		}
		if (ev.kind == ZL_EV_CLOSED) { s->fatal = -EPIPE; return s->fatal; }
		if (ev.kind == ZL_EV_REVOKED) { s->fatal = -EPERM; return s->fatal; }   /* ijazat gayi: reconnect nahi */
		if (ev.kind == ZL_EV_MOVED && ev.data_fd >= 0 && ev.page_fd >= 0) {
			struct zl_attach_opts ao = { .wait_mode = s->o.open.wait_mode, .spin_ns = s->o.open.spin_ns,
			                             .history = ZL_RING_MAX_SLOTS, .expect_schema = s->o.open.expect_schema };
			struct zl_ring_reader *nrd;
			int e = zl_ring_attach(ev.data_fd, ev.page_fd, &ao, &nrd);   /* naya ring: shuru se padho */
			close(ev.data_fd); close(ev.page_fd);
			if (e) return reconnect(s) ? s->fatal : 1;
			zl_ring_detach(s->rd);
			s->rd = nrd;
			s->st.moves++; s->disc_next = 1; changed = 1;
			continue;
		}
		if (ev.data_fd >= 0) close(ev.data_fd);
		if (ev.page_fd >= 0) close(ev.page_fd);
	}
	if (r == -ECONNRESET) return reconnect(s) ? s->fatal : 1;
	return changed;
}

int zl_stream_open(const char *path, const char *node, const struct zl_stream_opts *o, struct zl_stream **out)
{
	if (!path || !node || !o || !out) return -EINVAL;
	struct zl_stream *s = calloc(1, sizeof(*s));
	if (!s) return -ENOMEM;
	snprintf(s->path, sizeof s->path, "%s", path);
	snprintf(s->node, sizeof s->node, "%s", node);
	snprintf(s->name, sizeof s->name, "%s", o->client_name && o->client_name[0] ? o->client_name : "zl-stream");
	s->o = *o;
	if (!s->o.retry_ms) s->o.retry_ms = 5000;
	if (!s->o.check_ms) s->o.check_ms = 100;
	int e = try_open(s);
	if (e) { free(s); return e; }
	*out = s;
	return 0;
}

int zl_stream_pop(struct zl_stream *s, struct zl_sample_hdr *h, void *buf, size_t cap)
{
	for (int tries = 0; tries < 3; tries++) {
		if (s->fatal) return s->fatal;
		int k = zl_ring_pop(s->rd, h, buf, cap);
		if (k >= 0) {
			if (s->disc_next) { h->flags |= ZL_F_DISCONT; s->disc_next = 0; }
			s->st.samples++;
			return k;
		}
		if (k == -EMSGSIZE) return k;
		if (k == -EPROTO) { if (reconnect(s)) return s->fatal; continue; }   /* producer ne kachra likha */
		/* -EAGAIN: data nahi. Socket sirf har 1 ms pe dekho, taaki khaali ring pe har pop syscall na kare */
		int closed = atomic_load_explicit(&s->rd->hdr->state, memory_order_acquire) == ZL_RING_CLOSED;
		if (!closed && zl_now_ns() - s->last_check_ns < 1000000ull) return -EAGAIN;
		int c = handle_events(s);
		if (c < 0) return c;
		if (!c) {
			if (closed) { if (reconnect(s)) return s->fatal; continue; }   /* producer ne ring band kiya: naya dhoondho */
			return -EAGAIN;
		}
	}
	return -EAGAIN;
}

int zl_stream_wait(struct zl_stream *s, uint64_t deadline_ns)
{
	for (;;) {
		if (s->fatal) return s->fatal;
		uint64_t now = zl_now_ns(), slice = now + (uint64_t)s->o.check_ms * 1000000ull;
		if (deadline_ns && deadline_ns < slice) slice = deadline_ns;
		int r = zl_ring_wait(s->rd, slice);
		if (r == 0 || r == -EINTR) return r;
		if (r == -EAGAIN) continue;                     /* jhootha wake */
		int c = handle_events(s);                       /* -ETIMEDOUT (slice) ya -EPIPE (ring band) */
		if (c < 0) return c;
		if (c) return 0;                                /* naya ring: caller pop kare */
		if (r == -EPIPE) { if (reconnect(s)) return s->fatal; return 0; }
		if (deadline_ns && zl_now_ns() >= deadline_ns) return -ETIMEDOUT;
	}
}

void zl_stream_get_stats(const struct zl_stream *s, struct zl_stream_stats *st) { *st = s->st; }

void zl_stream_close(struct zl_stream *s)
{
	if (!s) return;
	if (s->c && s->rd && !s->fatal) zl_ring_client_close_stream(s->c, s->stream_id, s->rd);
	else if (s->rd) zl_ring_detach(s->rd);
	if (s->c) zl_ring_client_destroy(s->c);
	free(s);
}
