/* zl_ring_ctl.h: zl-ring control plane: server (broker) aur client.
 *
 * Server: jis process mein rings hain (jaise zl-hwd), wo ek Unix socket (SOCK_SEQPACKET) kholta hai
 * aur har ring ko ek node naam ("/hw/gyro") se register karta hai. App socket pe HELLO, OPEN bhejti
 * hai; server peer ki pehchaan (SO_PEERCRED, SO_PEERPIDFD) aur node ki policy dekh ke data memfd (RO)
 * aur reader page memfd (RW) SCM_RIGHTS se bhejta hai. Uske baad data sirf shared memory se jaata hai.
 *
 *   app                         server (broker thread)
 *   HELLO  ------------------>  peer uid/pid, HELLO_ACK
 *   OPEN "/hw/gyro" --------->  policy + rate + readers check, reader page
 *          <----------------    OPEN_ACK + [data fd, page fd]
 *   (fds check, mmap)
 *   START  ------------------>  reader active (producer ab iska tail/in_wait dekhta hai)
 *   ... zl_ring_pop / zl_ring_wait (socket ka koi kaam nahi) ...
 *   CLOSE  ------------------>  reader page free
 *
 * Threading: server ke saare calls ek hi (broker) thread se. Producer apne thread se push karta rahe.
 * Design: ../zl-ring.md "Control plane", "Security", "Failure aur crash cases".
 */
#ifndef ZL_RING_CTL_H
#define ZL_RING_CTL_H

#include "zl_ring.h"
#include <sys/types.h>

#ifdef __cplusplus
extern "C" {
#endif

#define ZL_CTL_MAX_NODES          32
#define ZL_CTL_MAX_STREAMS        8      /* ek client ke ek saath khule streams */
#define ZL_CTL_DEFAULT_CLIENTS    64
#define ZL_CTL_DEFAULT_HELLO_MS   1000   /* connect ke baad itne mein HELLO nahi = connection band */

/* ---------------- server ---------------- */

struct zl_peer { uid_t uid; gid_t gid; pid_t pid; };

/* node ki ijazat: uid ya gid list mein ho (ya any). Root ko koi chhoot nahi: list mein daalo. */
struct zl_node_policy {
	uint32_t any;                /* 1 = sab ko ijazat (sirf non-sensitive nodes) */
	uint32_t n_uid, n_gid;
	uid_t    uid[8];
	gid_t    gid[8];
	uint32_t max_readers;        /* 0 = ZL_MAX_READERS */
	uint32_t reliable;           /* 1 = is node ke readers ZL_RD_RELIABLE (sirf trusted readers wale node) */
	uint32_t require_token;      /* 1 = OPEN ke saath cap token fd zaroori (mic, camera, location) */
};

/* optional hook: zl-capd token check (services/cap ka zl_cap_verify). 0 = ijazat, -errno = mana.
   token_fd: OPEN ke saath aaya cap token fd, ya -1. rate_hz: jo rate milega (0 maanga to node ka).
   reason: mana karne ki wajah (app ko ERROR ke saath jaati hai), khaali chhod sakte ho. */
typedef int (*zl_authorize_fn)(void *ctx, const struct zl_peer *peer, const char *node, uint32_t rate_hz, int token_fd,
                               char *reason, size_t reason_cap);

/* optional hook: OPEN ke rate ke hisaab se ring chuno (jaise zl-hwd: 1 kHz gyro ka 100 Hz wala ring).
   *got_rate mein jo rate milega. NULL = mana (ERANGE). Hook ke bina node ka apna ring. */
typedef struct zl_ring *(*zl_select_ring_fn)(void *ctx, const char *node, uint32_t rate_hz, uint32_t *got_rate);

struct zl_ring_server_opts {
	const char     *path;            /* socket file, jaise /run/zl/hw.sock */
	const char     *name;            /* HELLO_ACK mein SERVER_NAME */
	mode_t          mode;            /* socket file ki permission (0 = 0666; asli ijazat node policy se) */
	uint32_t        max_clients;     /* 0 = 64 */
	uint32_t        hello_timeout_ms;/* 0 = 1000 */
	zl_authorize_fn authorize;
	void           *auth_ctx;
	zl_select_ring_fn select_ring;
	void           *select_ctx;
};

struct zl_ring_server_stats {
	uint32_t clients, streams;
	uint64_t accepted, rejected_full, dropped, bad_msgs, opens, open_errors;
};

struct zl_ring_server;
int  zl_ring_server_create(const struct zl_ring_server_opts *o, struct zl_ring_server **out);
/* ring ko naam se register karo. rate_hz = ring ka rate (OPEN mein isse zyada mana). ring server ka nahi hota:
   remove_node ke baad bhi ring ka owner hi destroy kare. */
int  zl_ring_server_add_node(struct zl_ring_server *s, const char *node, struct zl_ring *ring,
                             uint32_t rate_hz, const struct zl_node_policy *pol);
/* producer ne naya ring banaya (restart, config badla): node ke har reader ke liye naye ring pe reader page,
   EVENT MOVED + naye fds, purane ring ke readers free. Naya reader turant active (naye ring ka tail 0 se). */
int  zl_ring_server_replace_node(struct zl_ring_server *s, const char *node, struct zl_ring *new_ring, uint32_t rate_hz);
/* ijazat waapas: is uid ke (node "" = har node pe) saare streams band, client ko EVENT REVOKED.
   Lautaata hai kitne streams band hue. */
int  zl_ring_server_revoke(struct zl_ring_server *s, uid_t uid, const char *node);
/* node hatao: uske har reader ko EVENT CLOSED, reader pages free */
int  zl_ring_server_remove_node(struct zl_ring_server *s, const char *node);
/* poll + kaam. timeout_ms: -1 = jab tak kuch na ho. 0 ya -errno. */
int  zl_ring_server_run_once(struct zl_ring_server *s, int timeout_ms);
int  zl_ring_server_node_readers(const struct zl_ring_server *s, const char *node);
void zl_ring_server_get_stats(const struct zl_ring_server *s, struct zl_ring_server_stats *st);
void zl_ring_server_destroy(struct zl_ring_server *s);

/* ---------------- client ---------------- */

struct zl_open_opts {
	uint32_t rate_hz;            /* 0 = node ka rate */
	uint32_t wait_mode;          /* ZL_WAIT_* */
	uint32_t spin_ns;
	uint32_t history;
	uint64_t expect_schema;      /* 0 = koi bhi */
	int      cap_token_fd;       /* -1 = nahi */
};

struct zl_stream_info {
	uint64_t stream_id, schema_hash;
	uint32_t reader_idx, slot_size, slot_count, policy, rate_hz, sample_format, clock_id;
};

struct zl_ring_client;
/* connect + HELLO. timeout_ms har request ka (0 = 500). 0 ya -errno */
int  zl_ring_client_connect(const char *path, const char *name, int timeout_ms, struct zl_ring_client **out);
/* OPEN + fds check + attach + START. Server mana kare to uska code (-EPERM, -ENOENT, -ERANGE, -EBUSY ...),
   reason mein server ki line. Galti pe koi fd ya mapping nahi bachti. */
int  zl_ring_client_open(struct zl_ring_client *c, const char *node, const struct zl_open_opts *o,
                         struct zl_ring_reader **rd, struct zl_stream_info *info, char *reason, size_t reason_cap);
int  zl_ring_client_close_stream(struct zl_ring_client *c, uint64_t stream_id, struct zl_ring_reader *rd);
int  zl_ring_client_stats(struct zl_ring_client *c, uint64_t stream_id, struct zl_ring_stats *st);
int  zl_ring_client_ping(struct zl_ring_client *c);
/* server ka EVENT. MOVED mein naye ring ke fds (caller ke, band karne hain). */
struct zl_ring_event {
	uint32_t kind;               /* ZL_EV_CLOSED, ZL_EV_MOVED */
	uint64_t stream_id;
	int      data_fd, page_fd;   /* sirf MOVED, warna -1 */
	uint32_t slot_size, slot_count;
};
/* 1 = ek event, 0 = koi nahi (bina ruke), -ECONNRESET = server chala gaya (EOF) */
int  zl_ring_client_next_event(struct zl_ring_client *c, struct zl_ring_event *ev);
/* aasaan version: 1 + stream_id/kind (fds band kar deta hai), warna 0 */
int  zl_ring_client_poll_event(struct zl_ring_client *c, uint64_t *stream_id, uint32_t *kind);
int  zl_ring_client_fd(const struct zl_ring_client *c);
void zl_ring_client_destroy(struct zl_ring_client *c);

/* ---------------- zl_stream: crash ke baad khud wapas judne wala reader ----------------
 *
 * App ke liye sabse aasaan raasta. Producer/broker mare ya ring badle, app ko kuch nahi karna:
 *  - EVENT MOVED (producer ne naya ring banaya): naye ring pe chala jaata hai
 *  - server ka socket band (broker crash, zl-init restart karega): backoff ke saath reconnect + reopen
 *  - EVENT CLOSED (node jaan bujh ke hataya): -EPIPE, reconnect nahi
 *  - EVENT REVOKED (user ne ijazat waapas li): -EPERM, reconnect nahi
 * Har badlaav ke baad pehle sample pe ZL_F_DISCONT. Recovery pop/wait bulane wale thread mein hoti hai
 * (wait har check_ms pe socket dekhta hai, kyunki mara producer futex pe kisi ko nahi jagata).
 */
struct zl_stream_opts {
	struct zl_open_opts open;
	const char *client_name;
	uint32_t retry_ms;           /* server wapas aane ka kitna intezaar (0 = 5000) */
	uint32_t check_ms;           /* wait mein socket kitni der pe dekhna (0 = 100) */
};
struct zl_stream_stats { uint32_t reconnects, moves; uint64_t samples; };

struct zl_stream;
int  zl_stream_open(const char *path, const char *node, const struct zl_stream_opts *o, struct zl_stream **out);
/* >=0 payload bytes; -EAGAIN khaali; -EPIPE node band; -ENOTCONN server retry_ms mein nahi lauta; -EPERM ijazat gayi */
int  zl_stream_pop(struct zl_stream *s, struct zl_sample_hdr *h, void *buf, size_t cap);
/* 0 = data (ya ring badla: pop karo); -ETIMEDOUT, -EINTR, -EPIPE, -ENOTCONN, -EPERM */
int  zl_stream_wait(struct zl_stream *s, uint64_t deadline_ns);
void zl_stream_get_stats(const struct zl_stream *s, struct zl_stream_stats *st);
void zl_stream_close(struct zl_stream *s);

#ifdef __cplusplus
}
#endif
#endif
