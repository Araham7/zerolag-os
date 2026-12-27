/* zl_ring.c: libzl-ring ka cold path: create, reader pages, attach (saare checks), close, destroy.
 * Hot path: ../include/zl_ring_hot.h. Design: ../zl-ring.md
 */
#define _GNU_SOURCE
#include "zl_ring_hot.h"
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <sys/stat.h>

#ifndef MFD_NOEXEC_SEAL
#define MFD_NOEXEC_SEAL 0x0008U
#endif
#ifndef F_SEAL_FUTURE_WRITE
#define F_SEAL_FUTURE_WRITE 0x0010
#endif

#define ZL_DATA_SEALS (F_SEAL_SHRINK | F_SEAL_GROW | F_SEAL_FUTURE_WRITE | F_SEAL_SEAL)
#define ZL_PAGE_SEALS (F_SEAL_SHRINK | F_SEAL_GROW | F_SEAL_SEAL)

static size_t page_round(size_t n)
{
	long ps = sysconf(_SC_PAGESIZE);
	if (ps <= 0) ps = 4096;
	return (n + (size_t)ps - 1) & ~((size_t)ps - 1);
}

static int zl__memfd(const char *name)
{
	int fd = memfd_create(name, MFD_CLOEXEC | MFD_ALLOW_SEALING | MFD_NOEXEC_SEAL);
	if (fd < 0 && errno == EINVAL) fd = memfd_create(name, MFD_CLOEXEC | MFD_ALLOW_SEALING); /* purana kernel */
	return fd < 0 ? -errno : fd;
}

static size_t zl__ring_size(uint32_t slot_size, uint32_t count)
{
	return page_round((size_t)ZL_RING_HDR_SIZE + (size_t)slot_size * count);
}

zl_ring_trace_fn_t zl_ring_trace_fn;

int zl_ring_create(const struct zl_ring_params *p, struct zl_ring **out)
{
	if (!p || !out) return -EINVAL;
	uint32_t c = p->slot_count;
	if (c < 2 || c > ZL_RING_MAX_SLOTS || (c & (c - 1))) return -EINVAL;
	if (p->policy > ZL_POLICY_DROP_NEWEST) return -EINVAL;
	uint64_t ss = ((uint64_t)p->slot_payload + ZL_SLOT_OVERHEAD + ZL_CACHELINE - 1) & ~(uint64_t)(ZL_CACHELINE - 1);
	if (ss > 65536) return -EINVAL;               /* len uint16 hai: payload 64 KiB se kam */

	struct zl_ring *r = calloc(1, sizeof(*r));
	if (!r) return -ENOMEM;
	for (int i = 0; i < ZL_MAX_READERS; i++) r->page_fd[i] = -1;
	int e;
	r->data_fd = zl__memfd(p->name ? p->name : "zl-ring");
	if (r->data_fd < 0) { e = r->data_fd; free(r); return e; }
	r->map_size = zl__ring_size((uint32_t)ss, c);
	if (ftruncate(r->data_fd, (off_t)r->map_size)) { e = -errno; goto fail; }
	void *m = mmap(NULL, r->map_size, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_POPULATE, r->data_fd, 0);
	if (m == MAP_FAILED) { e = -errno; goto fail; }
	if (!(p->flags & ZL_RING_NO_MLOCK)) mlock(m, r->map_size);   /* fail ho to bhi chalega (RLIMIT_MEMLOCK) */

	r->hdr = m; r->base = m;
	r->mask = c - 1; r->slot_size = (uint32_t)ss; r->policy = p->policy;
	struct zl_ring_hdr *h = r->hdr;
	h->magic = ZL_RING_MAGIC; h->ver_major = ZL_RING_VER_MAJOR; h->ver_minor = ZL_RING_VER_MINOR;
	h->hdr_size = ZL_RING_HDR_SIZE; h->slot_size = (uint32_t)ss; h->slot_count = c;
	h->policy = p->policy; h->clock_id = p->clock_id ? p->clock_id : CLOCK_MONOTONIC;
	h->features = p->features | ((p->flags & ZL_RING_NO_TRACE) ? ZL_FEAT_NO_TRACE : 0); h->sample_format = p->sample_format; h->kind = ZL_KIND_QUEUE;
	h->stream_id = p->stream_id; h->schema_hash = p->schema_hash; h->period_ns = p->period_ns;
	snprintf(h->name, sizeof(h->name), "%s", p->name ? p->name : "");
	atomic_store_explicit(&h->state, ZL_RING_LIVE, memory_order_release);

	/* ab koi naya writable mapping ya write() nahi; hamari mapping likhti rahegi */
	if (fcntl(r->data_fd, F_ADD_SEALS, ZL_DATA_SEALS)) { e = -errno; munmap(m, r->map_size); goto fail; }
	*out = r;
	return 0;
fail:
	close(r->data_fd);
	free(r);
	return e;
}

int zl_ring_data_fd(const struct zl_ring *r) { return r->data_fd; }

int zl_ring_reader_alloc(struct zl_ring *r, uint32_t flags, int *page_fd, uint32_t *idx)
{
	if (!r || !page_fd || !idx) return -EINVAL;
	uint32_t free_bits = ~r->used_mask & ((1u << ZL_MAX_READERS) - 1);
	if (!free_bits) return -ENOSPC;
	uint32_t i = (uint32_t)__builtin_ctz(free_bits);
	int fd = zl__memfd("zl-ring-reader");
	if (fd < 0) return fd;
	int e;
	if (ftruncate(fd, sizeof(struct zl_reader_page)) || fcntl(fd, F_ADD_SEALS, ZL_PAGE_SEALS)) { e = -errno; close(fd); return e; }
	void *m = mmap(NULL, sizeof(struct zl_reader_page), PROT_READ, MAP_SHARED, fd, 0);
	if (m == MAP_FAILED) { e = -errno; close(fd); return e; }
	r->rpage[i] = m;
	r->page_fd[i] = fd;
	r->used_mask |= 1u << i;
	if (flags & ZL_RD_RELIABLE) atomic_fetch_or_explicit(&r->reliable_mask, 1u << i, memory_order_release);
	*page_fd = fd; *idx = i;
	return 0;
}

int zl_ring_reader_activate(struct zl_ring *r, uint32_t idx)
{
	if (idx >= ZL_MAX_READERS || !(r->used_mask & (1u << idx))) return -EINVAL;
	atomic_fetch_or_explicit(&r->active_mask, 1u << idx, memory_order_release);
	return 0;
}

/* mask se hatao; page tab unmap jab producer purani mask wala commit khatam kar le (qs_gen badle)
   ya ring LIVE na ho. Broker thread se bulao, producer ke hot path se nahi. */
void zl_ring_reader_free(struct zl_ring *r, uint32_t idx)
{
	if (idx >= ZL_MAX_READERS || !(r->used_mask & (1u << idx))) return;
	atomic_fetch_and_explicit(&r->active_mask, ~(1u << idx), memory_order_seq_cst);
	atomic_fetch_and_explicit(&r->reliable_mask, ~(1u << idx), memory_order_seq_cst);
	/* grace period: producer shayad purani mask ke saath commit ke beech ho. Ek commit poora hone
	   (qs_gen badle) ya ring LIVE na rahe tak ruko, zyada se zyada ~10 ms (idle producer). */
	uint64_t g = atomic_load_explicit(&r->qs_gen, memory_order_acquire);
	for (int i = 0; i < 100; i++) {
		if (atomic_load_explicit(&r->qs_gen, memory_order_acquire) != g) break;
		if (atomic_load_explicit(&r->hdr->state, memory_order_acquire) != ZL_RING_LIVE) break;
		struct timespec ts = { 0, 100000 };
		nanosleep(&ts, NULL);
	}
	munmap((void *)r->rpage[idx], sizeof(struct zl_reader_page));
	close(r->page_fd[idx]);
	r->rpage[idx] = NULL; r->page_fd[idx] = -1;
	r->used_mask &= ~(1u << idx);
}

void zl_ring_mark_discont(struct zl_ring *r)
{
	atomic_fetch_add_explicit(&r->hdr->generation, 1, memory_order_release);
	r->discont_pending = 1;
}

void zl_ring_close(struct zl_ring *r)
{
	atomic_store_explicit(&r->hdr->state, ZL_RING_CLOSED, memory_order_seq_cst);
	zl__wake(r);                               /* sone wale readers -EPIPE dekhenge */
}

void zl_ring_destroy(struct zl_ring *r)
{
	if (!r) return;
	if (atomic_load_explicit(&r->hdr->state, memory_order_acquire) != ZL_RING_CLOSED) zl_ring_close(r);
	for (int i = 0; i < ZL_MAX_READERS; i++)
		if (r->used_mask & (1u << i)) { munmap((void *)r->rpage[i], sizeof(struct zl_reader_page)); close(r->page_fd[i]); }
	munmap(r->base, r->map_size);
	close(r->data_fd);
	free(r);
}

/* ---------------- reader attach ---------------- */

int zl_ring_attach(int data_fd, int page_fd, const struct zl_attach_opts *o, struct zl_ring_reader **out)
{
	static const struct zl_attach_opts defo = { 0 };
	if (!out) return -EINVAL;
	if (!o) o = &defo;
	if (o->wait_mode > ZL_WAIT_HYBRID) return -EINVAL;

	/* seals: SHRINK ke bina producer file chhoti karke SIGBUS dila sakta hai */
	int seals = fcntl(data_fd, F_GET_SEALS);
	if (seals < 0) return -EBADF;
	if ((seals & ZL_DATA_SEALS) != ZL_DATA_SEALS) return -EINVAL;
	int pseals = fcntl(page_fd, F_GET_SEALS);
	if (pseals < 0) return -EBADF;
	if ((pseals & (F_SEAL_SHRINK | F_SEAL_GROW)) != (F_SEAL_SHRINK | F_SEAL_GROW)) return -EINVAL;

	struct stat st, pst;
	if (fstat(data_fd, &st) || fstat(page_fd, &pst)) return -EBADF;
	if ((size_t)st.st_size < ZL_RING_HDR_SIZE || pst.st_size != sizeof(struct zl_reader_page)) return -EINVAL;

	/* pehle sirf header map, geometry ki apni copy, validate */
	const struct zl_ring_hdr *h0 = mmap(NULL, ZL_RING_HDR_SIZE, PROT_READ, MAP_SHARED, data_fd, 0);
	if (h0 == MAP_FAILED) return -errno;
	struct zl_ring_hdr g;
	memcpy(&g, h0, offsetof(struct zl_ring_hdr, head));
	munmap((void *)h0, ZL_RING_HDR_SIZE);
	if (g.magic != ZL_RING_MAGIC) return -EINVAL;
	if (g.ver_major != ZL_RING_VER_MAJOR) return -EPROTONOSUPPORT;
	if (g.hdr_size != ZL_RING_HDR_SIZE) return -EINVAL;
	if (g.slot_size < 64 || g.slot_size % 64 || g.slot_size > 65536) return -EINVAL;
	if (g.slot_count < 2 || g.slot_count > ZL_RING_MAX_SLOTS || (g.slot_count & (g.slot_count - 1))) return -EINVAL;
	size_t size = zl__ring_size(g.slot_size, g.slot_count);
	if ((size_t)st.st_size != size) return -EINVAL;
	if (o->expect_format && g.sample_format != o->expect_format) return -ENOTSUP;
	if (o->expect_schema && g.schema_hash != o->expect_schema) return -ENOTSUP;

	struct zl_ring_reader *rd = calloc(1, sizeof(*rd));
	if (!rd) return -ENOMEM;
	int e;
	rd->data_fd = rd->page_fd = -1;
	rd->scratch = malloc(g.slot_size);
	rd->data_fd = fcntl(data_fd, F_DUPFD_CLOEXEC, 0);
	rd->page_fd = fcntl(page_fd, F_DUPFD_CLOEXEC, 0);
	if (!rd->scratch || rd->data_fd < 0 || rd->page_fd < 0) { e = -ENOMEM; goto fail; }
	void *m = mmap(NULL, size, PROT_READ, MAP_SHARED | MAP_POPULATE, rd->data_fd, 0);
	if (m == MAP_FAILED) { e = -errno; goto fail; }
	void *pg = mmap(NULL, sizeof(struct zl_reader_page), PROT_READ | PROT_WRITE, MAP_SHARED, rd->page_fd, 0);
	if (pg == MAP_FAILED) { e = -errno; munmap(m, size); goto fail; }
	mlock(m, size);
	rd->hdr = m; rd->base = m; rd->page = pg; rd->map_size = size;
	rd->mask = g.slot_count - 1; rd->count = g.slot_count;
	rd->slot_size = g.slot_size; rd->payload_max = (uint32_t)ZL_PAYLOAD_MAX(g.slot_size);
	rd->wait_mode = o->wait_mode; rd->spin_ns = o->spin_ns ? o->spin_ns : 20000;
	rd->generation = atomic_load_explicit(&rd->hdr->generation, memory_order_acquire);

	uint64_t head = atomic_load_explicit(&rd->hdr->head, memory_order_acquire);
	uint64_t hist = o->history;
	if (hist > rd->count - 1) hist = rd->count - 1;
	if (hist > head) hist = head;
	rd->tail_local = head - hist;
	rd->page->wait_mode = o->wait_mode;
	atomic_store_explicit(&rd->page->tail, rd->tail_local, memory_order_release);
	*out = rd;
	return 0;
fail:
	if (rd->data_fd >= 0) close(rd->data_fd);
	if (rd->page_fd >= 0) close(rd->page_fd);
	free(rd->scratch);
	free(rd);
	return e;
}

void zl_ring_detach(struct zl_ring_reader *rd)
{
	if (!rd) return;
	munmap((void *)rd->base, rd->map_size);
	munmap(rd->page, sizeof(struct zl_reader_page));
	close(rd->data_fd); close(rd->page_fd);
	free(rd->scratch);
	free(rd);
}

void zl_ring_stats_get(const struct zl_ring_reader *rd, struct zl_ring_stats *st)
{
	st->head = atomic_load_explicit(&rd->hdr->head, memory_order_acquire);
	st->dropped = atomic_load_explicit(&rd->hdr->dropped, memory_order_relaxed);
	st->wakes = atomic_load_explicit(&rd->hdr->wakes, memory_order_relaxed);
	st->generation = atomic_load_explicit(&rd->hdr->generation, memory_order_relaxed);
	st->state = atomic_load_explicit(&rd->hdr->state, memory_order_relaxed);
	st->tail = atomic_load_explicit(&rd->page->tail, memory_order_relaxed);
	st->lost = atomic_load_explicit(&rd->page->lost, memory_order_relaxed);
	st->pops = atomic_load_explicit(&rd->page->pops, memory_order_relaxed);
}
