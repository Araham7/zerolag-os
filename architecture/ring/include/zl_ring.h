/* zl_ring.h: libzl-ring ka public header (structs, constants, cold path API).
 *
 * zl-ring: ek producer shared memory (memfd) ring mein timestamp ke saath sample likhta hai,
 * aur kai readers bina copy ke, bina lock ke padhte hain. Poora design: ../zl-ring.md
 *
 * Yahan: memory layout (v2 header line 0), create/attach (seals ke checks), reader pages,
 * close/destroy, stats. Hot path (reserve/commit/push/pop/wait) zl_ring_hot.h mein, static inline.
 * Control plane (socket, TLV, zl-hwd broker) is library ka hissa nahi.
 */
#ifndef ZL_RING_H
#define ZL_RING_H

#include <stdint.h>
#include <stddef.h>
#include <stdatomic.h>
#include <stdalign.h>
#include <assert.h>

#ifdef __cplusplus
extern "C" {
#endif

#define ZL_RING_MAGIC      0x5A4C5247u   /* "ZLRG" */
#define ZL_RING_VER_MAJOR  1
#define ZL_RING_VER_MINOR  1             /* 1 = v2 header line 0 (kind, schema_hash, period_ns) */
#define ZL_CACHELINE       64
#define ZL_RING_HDR_SIZE   4096u         /* header ka poora ek page */
#define ZL_MAX_READERS     16
#define ZL_RING_MAX_SLOTS  (1u << 20)

enum zl_ring_policy { ZL_POLICY_OVERWRITE = 0, ZL_POLICY_DROP_NEWEST = 1 };
enum zl_ring_state  { ZL_RING_INIT = 0, ZL_RING_LIVE = 1, ZL_RING_CLOSED = 2 };
enum zl_ring_kind   { ZL_KIND_QUEUE = 0, ZL_KIND_MAILBOX = 1, ZL_KIND_DESC = 2 };
enum zl_wait_mode   { ZL_WAIT_FUTEX = 0, ZL_WAIT_SPIN = 1, ZL_WAIT_HYBRID = 2 };
enum zl_event_kind  { ZL_EV_CLOSED = 1, ZL_EV_MOVED = 2, ZL_EV_REVOKED = 3 };   /* control socket ka EVENT */

#define ZL_FEAT_DESC        (1u << 0)
#define ZL_FEAT_RETURN_RING (1u << 1)

#define ZL_RING_NO_MLOCK    (1u << 0)    /* zl_ring_params.flags */
#define ZL_RING_NO_TRACE    (1u << 1)    /* zl_ring_params.flags: is ring ke push/pop trace mat karo (zl-trace, zl-log ke apne rings) */
#define ZL_FEAT_NO_TRACE    (1u << 15)   /* header features: wahi, reader ko bhi pata chale */

/* Trace hook: libzl-trace (ZL_TRACE_DIR ho tab) ise set karta hai. NULL = band (hot path mein ek load + branch).
 * dir 0 = push, 1 = pop; name = ring ka naam (shared header), seq = sample ka seq. */
typedef void (*zl_ring_trace_fn_t)(int dir, const char *name, uint32_t seq);
extern zl_ring_trace_fn_t zl_ring_trace_fn;
#define ZL_RD_RELIABLE      (1u << 0)    /* reader_alloc flags: DROP_NEWEST mein iska tail gina jaata hai */

/* sample flags */
#define ZL_F_DROPPED   0x0001  /* is sample se pehle producer ne samples chhode (DROP_NEWEST) */
#define ZL_F_CLIPPED   0x0002
#define ZL_F_TS_USER   0x0004
#define ZL_F_DISCONT   0x0008  /* producer restart / config badla (generation++) */
#define ZL_F_RING_LOST 0x0010  /* sirf reader ki copy mein: is reader ne overwrite se samples khoye */
#define ZL_F_DESC      0x0100

/* ---------- shared memory layout ---------- */

struct zl_ring_hdr {
	/* line 0: geometry. create pe ek baar likhi, phir kabhi nahi (v2 layout). */
	uint32_t magic;
	uint16_t ver_major;
	uint16_t ver_minor;
	uint32_t hdr_size;
	uint32_t slot_size;      /* 64 ka multiple */
	uint32_t slot_count;     /* 2 ki power */
	uint32_t policy;
	uint32_t clock_id;       /* CLOCK_MONOTONIC */
	uint32_t features;
	uint32_t sample_format;
	uint32_t kind;           /* ZL_KIND_* (abhi sirf QUEUE) */
	uint64_t stream_id;
	uint64_t schema_hash;    /* data format ka hash, attach pe milaya jaata hai */
	uint64_t period_ns;      /* nominal period, 0 = irregular */

	/* line 1: debug naam */
	char     name[ZL_CACHELINE];

	/* line 2: producer ki live state */
	alignas(ZL_CACHELINE) _Atomic uint64_t head;
	_Atomic uint32_t state;
	_Atomic uint32_t generation; /* v1 ka epoch: restart/config badla to ++ */
	_Atomic uint64_t dropped;
	_Atomic uint64_t wakes;
	uint8_t  _pad2[ZL_CACHELINE - 32];

	/* line 3: futex word */
	alignas(ZL_CACHELINE) _Atomic uint32_t wake_word;
	uint8_t  _pad3[ZL_CACHELINE - 4];

	uint8_t  _rsv[ZL_RING_HDR_SIZE - 4 * ZL_CACHELINE];
};
static_assert(sizeof(struct zl_ring_hdr) == ZL_RING_HDR_SIZE, "header ek page");
static_assert(offsetof(struct zl_ring_hdr, stream_id) == 40, "v2 line 0");
static_assert(offsetof(struct zl_ring_hdr, period_ns) == 56, "v2 line 0");
static_assert(offsetof(struct zl_ring_hdr, name) == 64, "line 1");
static_assert(offsetof(struct zl_ring_hdr, head) == 128, "head line 2 pe");
static_assert(offsetof(struct zl_ring_hdr, wake_word) == 192, "wake_word line 3 pe");

struct zl_sample_hdr {
	uint64_t ts_ns;      /* hardware ke paas liya timestamp */
	uint32_t seq;        /* source ka apna counter */
	uint16_t len;        /* payload bytes */
	uint16_t flags;      /* ZL_F_* */
};
static_assert(sizeof(struct zl_sample_hdr) == 16, "16 bytes");

struct zl_slot {
	_Atomic uint64_t     seq;  /* 0 = kabhi nahi, 2p+1 = p likha ja raha, 2p+2 = p tayyar */
	struct zl_sample_hdr s;
	uint8_t              payload[];
};
static_assert(sizeof(struct zl_slot) == 24, "slot overhead 24");
#define ZL_SLOT_OVERHEAD   (sizeof(struct zl_slot))
#define ZL_PAYLOAD_MAX(ss) ((ss) - ZL_SLOT_OVERHEAD)

/* har reader ka apna page (alag memfd). Sirf wahi reader likhta hai, producer RO padhta hai. */
struct zl_reader_page {
	alignas(ZL_CACHELINE) _Atomic uint64_t tail;
	_Atomic uint32_t in_wait;
	uint32_t         wait_mode;
	_Atomic uint64_t lost;
	_Atomic uint64_t pops;
	uint8_t  _pad[ZL_CACHELINE - 32];
	uint8_t  _rsv[4096 - ZL_CACHELINE];
};
static_assert(sizeof(struct zl_reader_page) == 4096, "ek page");

/* ---------- private handles ---------- */

struct zl_ring {                         /* producer ki handle (ek thread) */
	struct zl_ring_hdr *hdr;
	uint8_t            *base;
	uint64_t            head_local;
	uint64_t            mask;
	uint32_t            slot_size;
	uint32_t            policy;
	uint32_t            drop_pending;
	uint32_t            discont_pending;
	_Atomic uint32_t    active_mask;     /* reader_activate/free badalte hain */
	_Atomic uint32_t    reliable_mask;
	const struct zl_reader_page *rpage[ZL_MAX_READERS];   /* RO mappings */
	int                 page_fd[ZL_MAX_READERS];          /* producer ki apni copy, destroy pe band */
	uint32_t            used_mask;
	_Atomic uint64_t    qs_gen;          /* har commit ke end pe ++ (reader_free ka grace period) */
	int                 data_fd;
	size_t              map_size;
};

struct zl_ring_reader {                  /* reader ki handle (ek thread) */
	const struct zl_ring_hdr *hdr;       /* RO mapping */
	const uint8_t            *base;
	struct zl_reader_page    *page;      /* RW, sirf mera */
	uint64_t tail_local;
	uint64_t mask, count;
	uint32_t slot_size, payload_max;
	uint32_t wait_mode;
	uint32_t spin_ns;
	uint32_t generation;                 /* aakhri dekha generation (DISCONT ke liye) */
	uint8_t *scratch;
	int      data_fd, page_fd;
	size_t   map_size;
};

typedef struct { uint64_t pos; uint64_t seq; } zl_peek_t;

/* ---------- cold path API (src/zl_ring.c) ---------- */

struct zl_ring_params {
	const char *name;          /* debug naam, 63 chars tak */
	uint32_t slot_payload;     /* chahiye payload bytes; slot_size isse 64 tak round */
	uint32_t slot_count;       /* 2 ki power, 2 .. 2^20 */
	uint32_t policy;           /* ZL_POLICY_* */
	uint32_t clock_id;         /* 0 = CLOCK_MONOTONIC */
	uint32_t sample_format;
	uint32_t features;
	uint32_t flags;            /* ZL_RING_NO_MLOCK */
	uint64_t stream_id;
	uint64_t schema_hash;
	uint64_t period_ns;
};

int  zl_ring_create(const struct zl_ring_params *p, struct zl_ring **out);
int  zl_ring_data_fd(const struct zl_ring *r);
int  zl_ring_reader_alloc(struct zl_ring *r, uint32_t flags, int *page_fd, uint32_t *idx);
int  zl_ring_reader_activate(struct zl_ring *r, uint32_t idx);
void zl_ring_reader_free(struct zl_ring *r, uint32_t idx);
void zl_ring_mark_discont(struct zl_ring *r);
void zl_ring_close(struct zl_ring *r);
void zl_ring_destroy(struct zl_ring *r);

struct zl_attach_opts {
	uint32_t wait_mode;        /* ZL_WAIT_* */
	uint32_t spin_ns;          /* HYBRID: itna spin, phir futex */
	uint32_t history;          /* kitne purane samples se shuru (0 = sirf naya) */
	uint32_t expect_format;    /* 0 = koi bhi */
	uint64_t expect_schema;    /* 0 = koi bhi */
};

/* fds dup kiye jaate hain; caller apne fds khud band kare */
int  zl_ring_attach(int data_fd, int page_fd, const struct zl_attach_opts *o, struct zl_ring_reader **out);
void zl_ring_detach(struct zl_ring_reader *rd);

struct zl_ring_stats { uint64_t head, dropped, wakes, tail, lost, pops; uint32_t generation, state; };
void zl_ring_stats_get(const struct zl_ring_reader *rd, struct zl_ring_stats *st);

#ifdef __cplusplus
}
#endif
#endif
