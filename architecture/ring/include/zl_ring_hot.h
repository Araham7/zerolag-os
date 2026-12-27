/* zl_ring_hot.h: libzl-ring ka hot path, header-only static inline.
 *
 * Producer: zl_ring_reserve() -> payload likho -> zl_ring_commit()  (ya zl_ring_push() copy ke saath)
 * Reader:   zl_ring_pop() / zl_ring_pop_latest() / zl_ring_peek()+peek_end(), aur zl_ring_wait()
 *
 * Koi lock nahi, koi malloc nahi. Producer kabhi kisi reader ka intezaar nahi karta.
 * Memory ordering ka hisaab: ../zl-ring.md "Memory ordering: kyun sahi hai".
 */
#ifndef ZL_RING_HOT_H
#define ZL_RING_HOT_H

#include "zl_ring.h"
#include <errno.h>
#include <limits.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/syscall.h>
#include <linux/futex.h>

static inline struct zl_slot *zl__slot(const uint8_t *base, uint32_t slot_size, uint64_t mask, uint64_t pos)
{
	return (struct zl_slot *)(base + ZL_RING_HDR_SIZE + (pos & mask) * slot_size);
}

static inline uint64_t zl_now_ns(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

static inline void zl__cpu_relax(void)
{
#if defined(__aarch64__)
	__asm__ __volatile__("yield" ::: "memory");
#elif defined(__x86_64__) || defined(__i386__)
	__asm__ __volatile__("pause" ::: "memory");
#else
	__asm__ __volatile__("" ::: "memory");
#endif
}

/* ---------------- producer ---------------- */

static inline int zl__room(const struct zl_ring *r, uint64_t h)
{
	uint32_t m = atomic_load_explicit(&r->reliable_mask, memory_order_acquire)
	           & atomic_load_explicit(&r->active_mask, memory_order_acquire);
	while (m) {
		int i = __builtin_ctz(m); m &= m - 1;
		uint64_t t = atomic_load_explicit(&r->rpage[i]->tail, memory_order_acquire);
		if (h - t >= r->mask + 1) return 0;   /* is reliable reader ka purana slot abhi padha nahi */
	}
	return 1;
}

static inline void zl__wake(struct zl_ring *r)
{
	atomic_fetch_add_explicit(&r->hdr->wake_word, 1, memory_order_seq_cst);
	syscall(SYS_futex, &r->hdr->wake_word, FUTEX_WAKE, INT_MAX, NULL, NULL, 0);
	atomic_fetch_add_explicit(&r->hdr->wakes, 1, memory_order_relaxed);
}

/* NULL = DROP_NEWEST mein jagah nahi (sample chhodo, block kabhi nahi) */
static inline void *zl_ring_reserve(struct zl_ring *r, struct zl_sample_hdr **sh)
{
	uint64_t h = r->head_local;
	if (r->policy == ZL_POLICY_DROP_NEWEST && !zl__room(r, h)) {
		r->drop_pending++;
		return NULL;
	}
	struct zl_slot *s = zl__slot(r->base, r->slot_size, r->mask, h);
	atomic_store_explicit(&s->seq, 2 * h + 1, memory_order_relaxed);
	atomic_thread_fence(memory_order_release);   /* odd seq data se pehle dikhe */
	*sh = &s->s;
	(*sh)->flags = 0;
	return s->payload;
}

static inline void zl_ring_commit(struct zl_ring *r)
{
	uint64_t h = r->head_local;
	struct zl_slot *s = zl__slot(r->base, r->slot_size, r->mask, h);
	if (r->drop_pending) {
		s->s.flags |= ZL_F_DROPPED;
		atomic_fetch_add_explicit(&r->hdr->dropped, r->drop_pending, memory_order_relaxed);
		r->drop_pending = 0;
	}
	if (r->discont_pending) { s->s.flags |= ZL_F_DISCONT; r->discont_pending = 0; }
	atomic_store_explicit(&s->seq, 2 * h + 2, memory_order_release);
	r->head_local = h + 1;
	atomic_store_explicit(&r->hdr->head, h + 1, memory_order_seq_cst);

	uint32_t m = atomic_load_explicit(&r->active_mask, memory_order_acquire);
	while (m) {
		int i = __builtin_ctz(m); m &= m - 1;
		if (atomic_load_explicit(&r->rpage[i]->in_wait, memory_order_seq_cst)) {
			zl__wake(r);          /* ek wake sab sone walon ko jagata hai */
			break;
		}
	}
	atomic_fetch_add_explicit(&r->qs_gen, 1, memory_order_release);
}

/* 0, -ENOBUFS (DROP_NEWEST mein jagah nahi), -EMSGSIZE */
static inline int zl_ring_push(struct zl_ring *r, const void *data, uint16_t len,
                               uint64_t ts_ns, uint32_t src_seq, uint16_t flags)
{
	struct zl_sample_hdr *sh;
	if (len > ZL_PAYLOAD_MAX(r->slot_size)) return -EMSGSIZE;
	void *p = zl_ring_reserve(r, &sh);
	if (!p) return -ENOBUFS;
	memcpy(p, data, len);
	sh->ts_ns = ts_ns; sh->seq = src_seq; sh->len = len; sh->flags |= flags;
	zl_ring_trace_fn_t tf = zl_ring_trace_fn;       /* commit se pehle: push ka pal pop se pehle hi dikhe */
	if (tf && !(r->hdr->features & ZL_FEAT_NO_TRACE)) tf(0, r->hdr->name, src_seq);
	zl_ring_commit(r);
	return 0;
}

/* ---------------- reader ---------------- */

static inline void zl__add_lost(struct zl_ring_reader *rd, uint64_t n)
{
	if (n) atomic_fetch_add_explicit(&rd->page->lost, n, memory_order_relaxed);
}

/* relaxed word copy: C11 mein data race nahi (seqlock pattern) */
static inline void zl__copy_relaxed(void *dst, const void *src, size_t n)
{
	uint64_t *d = (uint64_t *)dst;
	const _Atomic uint64_t *s = (const _Atomic uint64_t *)src;
	size_t w = (n + 7) / 8;
	for (size_t i = 0; i < w; i++) d[i] = atomic_load_explicit(&s[i], memory_order_relaxed);
}

static inline uint16_t zl__gen_flag(struct zl_ring_reader *rd)
{
	uint32_t g = atomic_load_explicit(&rd->hdr->generation, memory_order_relaxed);
	if (g == rd->generation) return 0;
	rd->generation = g;
	return ZL_F_DISCONT;
}

/* >=0: payload bytes. -EAGAIN khaali, -EMSGSIZE buf chhota (tail nahi badhta), -EPROTO producer kharab */
static inline int zl_ring_pop(struct zl_ring_reader *rd, struct zl_sample_hdr *out, void *buf, size_t cap)
{
	uint64_t t = rd->tail_local, lost_now = 0;
	for (;;) {
		uint64_t h = atomic_load_explicit(&rd->hdr->head, memory_order_acquire);
		if (h == t) { rd->tail_local = t; zl__add_lost(rd, lost_now); return -EAGAIN; }
		if (h < t)  return -EPROTO;
		if (h - t > rd->count) { uint64_t nt = h - rd->count + 1; lost_now += nt - t; t = nt; }

		const struct zl_slot *s = zl__slot(rd->base, rd->slot_size, rd->mask, t);
		uint64_t s1 = atomic_load_explicit(&s->seq, memory_order_acquire);
		if (s1 != 2 * t + 2) {
			if (s1 < 2 * t + 2) return -EPROTO;
			lost_now++; t++; continue;               /* overwrite ho chuka */
		}
		struct zl_sample_hdr tmp;
		zl__copy_relaxed(&tmp, &s->s, sizeof tmp);
		size_t n = tmp.len;
		if (n > rd->payload_max) n = rd->payload_max;  /* torn len se bhi overflow nahi */
		if (n > cap) n = cap;
		zl__copy_relaxed(rd->scratch, s->payload, n);
		atomic_thread_fence(memory_order_acquire);
		uint64_t s2 = atomic_load_explicit(&s->seq, memory_order_relaxed);
		if (s2 != s1) { lost_now++; t++; continue; }  /* copy ke beech overwrite */

		if (tmp.len > rd->payload_max) return -EPROTO;
		if (tmp.len > cap) { rd->tail_local = t; zl__add_lost(rd, lost_now); return -EMSGSIZE; }
		memcpy(buf, rd->scratch, tmp.len);
		if (lost_now) tmp.flags |= ZL_F_RING_LOST;
		tmp.flags |= zl__gen_flag(rd);
		*out = tmp;
		t++;
		rd->tail_local = t;
		atomic_store_explicit(&rd->page->tail, t, memory_order_release);
		atomic_fetch_add_explicit(&rd->page->pops, 1, memory_order_relaxed);
		zl__add_lost(rd, lost_now);
		zl_ring_trace_fn_t tf = zl_ring_trace_fn;
		if (tf && !(rd->hdr->features & ZL_FEAT_NO_TRACE)) tf(1, rd->hdr->name, tmp.seq);
		return (int)tmp.len;
	}
}

/* sabse naya sample (beech wale skip; skip kiye hue lost mein nahi gine jaate) */
static inline int zl_ring_pop_latest(struct zl_ring_reader *rd, struct zl_sample_hdr *out, void *buf, size_t cap)
{
	uint64_t h = atomic_load_explicit(&rd->hdr->head, memory_order_acquire);
	if (h == 0 || h - 1 < rd->tail_local) return zl_ring_pop(rd, out, buf, cap);
	rd->tail_local = h - 1;
	int n = zl_ring_pop(rd, out, buf, cap);
	if (n == -EAGAIN) atomic_store_explicit(&rd->page->tail, rd->tail_local, memory_order_release);
	return n;
}

/* "Abhi ki halat" padho: ring ka aakhri sample, chahe reader ke judne se pehle likha gaya ho. Tail nahi
 * hilta (agla pop wahin se jahan tha). GPIO/button jaise state nodes ke liye, jahan badlaav kam aate hain
 * aur app ko judte hi value chahiye. >=0 bytes, -EAGAIN (kabhi kuch nahi likha), -EMSGSIZE, -EPROTO */
static inline int zl_ring_read_last(struct zl_ring_reader *rd, struct zl_sample_hdr *out, void *buf, size_t cap)
{
	for (int tries = 0; tries < 8; tries++) {
		uint64_t h = atomic_load_explicit(&rd->hdr->head, memory_order_acquire);
		if (h == 0) return -EAGAIN;
		uint64_t t = h - 1;
		const struct zl_slot *s = zl__slot(rd->base, rd->slot_size, rd->mask, t);
		uint64_t s1 = atomic_load_explicit(&s->seq, memory_order_acquire);
		if (s1 != 2 * t + 2) continue;               /* likha ja raha / aage nikal gaya: dobara */
		struct zl_sample_hdr tmp;
		zl__copy_relaxed(&tmp, &s->s, sizeof tmp);
		size_t n = tmp.len;
		if (n > rd->payload_max) n = rd->payload_max;
		if (n > cap) n = cap;
		zl__copy_relaxed(rd->scratch, s->payload, n);
		atomic_thread_fence(memory_order_acquire);
		if (atomic_load_explicit(&s->seq, memory_order_relaxed) != s1) continue;
		if (tmp.len > rd->payload_max) return -EPROTO;
		if (tmp.len > cap) return -EMSGSIZE;
		memcpy(buf, rd->scratch, tmp.len);
		tmp.flags |= zl__gen_flag(rd);
		*out = tmp;
		return (int)tmp.len;
	}
	return -EAGAIN;
}

/* zero-copy: slot ka pointer. Data tab tak verified nahi jab tak peek_end 0 na de. NULL = khaali */
static inline const void *zl_ring_peek(struct zl_ring_reader *rd, struct zl_sample_hdr *hdr, zl_peek_t *tok)
{
	uint64_t t = rd->tail_local;
	for (;;) {
		uint64_t h = atomic_load_explicit(&rd->hdr->head, memory_order_acquire);
		if (h <= t) return NULL;
		if (h - t > rd->count) { zl__add_lost(rd, h - rd->count + 1 - t); t = h - rd->count + 1; rd->tail_local = t; }
		const struct zl_slot *s = zl__slot(rd->base, rd->slot_size, rd->mask, t);
		uint64_t s1 = atomic_load_explicit(&s->seq, memory_order_acquire);
		if (s1 != 2 * t + 2) {
			if (s1 < 2 * t + 2) return NULL;
			zl__add_lost(rd, 1); t++; rd->tail_local = t; continue;
		}
		zl__copy_relaxed(hdr, &s->s, sizeof *hdr);
		if (hdr->len > rd->payload_max) hdr->len = (uint16_t)rd->payload_max;
		tok->pos = t; tok->seq = s1;
		return s->payload;
	}
}

/* 0 = jo padha sahi tha, tail aage. -ESTALE = beech mein overwrite, result phenko */
static inline int zl_ring_peek_end(struct zl_ring_reader *rd, const zl_peek_t *tok)
{
	const struct zl_slot *s = zl__slot(rd->base, rd->slot_size, rd->mask, tok->pos);
	atomic_thread_fence(memory_order_acquire);
	uint64_t s2 = atomic_load_explicit(&s->seq, memory_order_relaxed);
	rd->tail_local = tok->pos + 1;
	atomic_store_explicit(&rd->page->tail, rd->tail_local, memory_order_release);
	if (s2 != tok->seq) { zl__add_lost(rd, 1); return -ESTALE; }
	atomic_fetch_add_explicit(&rd->page->pops, 1, memory_order_relaxed);
	return 0;
}

/* data aane tak ruko. deadline_ns: absolute CLOCK_MONOTONIC, 0 = hamesha.
   0 = data hai, -ETIMEDOUT, -EINTR, -EPIPE (ring band), -EAGAIN (jhootha wake: loop karo) */
static inline int zl_ring_wait(struct zl_ring_reader *rd, uint64_t deadline_ns)
{
	uint64_t t = rd->tail_local;
	if (atomic_load_explicit(&rd->hdr->head, memory_order_acquire) != t) return 0;

	if (rd->wait_mode == ZL_WAIT_SPIN || rd->wait_mode == ZL_WAIT_HYBRID) {
		uint64_t until = rd->wait_mode == ZL_WAIT_HYBRID ? zl_now_ns() + rd->spin_ns : deadline_ns;
		if (deadline_ns && until > deadline_ns) until = deadline_ns;
		for (unsigned i = 0;; i++) {
			if (atomic_load_explicit(&rd->hdr->head, memory_order_acquire) != t) return 0;
			if ((i & 63) == 0) {
				if (atomic_load_explicit(&rd->hdr->state, memory_order_acquire) == ZL_RING_CLOSED) return -EPIPE;
				if (until && zl_now_ns() >= until) break;
			}
			zl__cpu_relax();
		}
		if (rd->wait_mode == ZL_WAIT_SPIN) return -ETIMEDOUT;
		if (deadline_ns && zl_now_ns() >= deadline_ns) return -ETIMEDOUT;
	}

	atomic_store_explicit(&rd->page->in_wait, 1, memory_order_seq_cst);
	uint32_t w = atomic_load_explicit(&rd->hdr->wake_word, memory_order_seq_cst);
	if (atomic_load_explicit(&rd->hdr->head, memory_order_seq_cst) != t) {
		atomic_store_explicit(&rd->page->in_wait, 0, memory_order_relaxed);
		return 0;
	}
	if (atomic_load_explicit(&rd->hdr->state, memory_order_seq_cst) == ZL_RING_CLOSED) {
		atomic_store_explicit(&rd->page->in_wait, 0, memory_order_relaxed);
		return -EPIPE;
	}
	struct timespec ts = { (time_t)(deadline_ns / 1000000000ull), (long)(deadline_ns % 1000000000ull) };
	long rc = syscall(SYS_futex, &rd->hdr->wake_word, FUTEX_WAIT_BITSET, w,
	                  deadline_ns ? &ts : NULL, NULL, FUTEX_BITSET_MATCH_ANY);
	int err = rc ? errno : 0;
	atomic_store_explicit(&rd->page->in_wait, 0, memory_order_relaxed);
	if (atomic_load_explicit(&rd->hdr->head, memory_order_acquire) != t) return 0;
	if (atomic_load_explicit(&rd->hdr->state, memory_order_acquire) == ZL_RING_CLOSED) return -EPIPE;
	if (err == ETIMEDOUT) return -ETIMEDOUT;
	if (err == EINTR) return -EINTR;
	return -EAGAIN;
}

#endif
