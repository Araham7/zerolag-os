/* zl_ring_proto.h: zl-ring control plane ka binary TLV protocol (v1).
 *
 * Socket: AF_UNIX SOCK_SEQPACKET (message boundary bachi rehti hai), fds SCM_RIGHTS se.
 * Ek message: zl_msg_hdr (16 bytes) + TLVs. Little-endian, har TLV 4-byte aligned.
 * Max 4096 bytes aur 8 fds. Parser kabhi malloc nahi karta: sab fixed struct zl_msg mein.
 * Design: ../zl-ring.md "Control plane".
 */
#ifndef ZL_RING_PROTO_H
#define ZL_RING_PROTO_H

#include <stdint.h>
#include <stddef.h>
#include "zl_ring.h"

#define ZL_PROTO_MAGIC    0x5A43u      /* "ZC" */
#define ZL_PROTO_VER      1
#define ZL_MSG_MAX        4096
#define ZL_MSG_MAX_FDS    8
#define ZL_NAME_MAX       63           /* NODE, CLIENT_NAME, SERVER_NAME */
#define ZL_REASON_MAX     128
#define ZL_MAX_FD_ROLES   8

enum zl_msg_type {
	ZL_MSG_HELLO = 1, ZL_MSG_HELLO_ACK = 2,
	ZL_MSG_OPEN = 3, ZL_MSG_OPEN_ACK = 4,
	ZL_MSG_START = 5, ZL_MSG_START_ACK = 6,    /* client ne fds check + mmap kar liye: ab reader active */
	ZL_MSG_CLOSE = 7, ZL_MSG_CLOSE_ACK = 8,
	ZL_MSG_STATS_REQ = 9, ZL_MSG_STATS = 10,
	ZL_MSG_PING = 11, ZL_MSG_PONG = 12,
	ZL_MSG_EVENT = 13,
	ZL_MSG_ERROR = 14,
	/* zl-capd (services/cap): wahi framing, naye types */
	ZL_MSG_CAP_REQ = 15, ZL_MSG_CAP_GRANT = 16,      /* app: token maango / token fd mila */
	ZL_MSG_CAP_VERIFY = 17, ZL_MSG_CAP_OK = 18,      /* broker: token fd check karo / sahi hai */
	ZL_MSG_CAP_REVOKE = 19, ZL_MSG_CAP_REVOKE_ACK = 20, /* admin revoke; capd se brokers ko event bhi */
	ZL_MSG_TYPE_MAX = 20
};

#define ZL_TAG_OPTIONAL 0x8000u        /* bit 15: anjaan ho to ignore */

enum zl_tag {
	ZL_T_PROTO_MIN = 1, ZL_T_PROTO_MAX = 2, ZL_T_PROTO = 3,
	ZL_T_CLIENT_NAME = 4, ZL_T_SERVER_NAME = 5, ZL_T_FEATURES = 6,
	ZL_T_NODE = 7, ZL_T_RATE_HZ = 8, ZL_T_WAIT_MODE = 9, ZL_T_HISTORY = 10,
	ZL_T_STREAM_ID = 11, ZL_T_READER_IDX = 12, ZL_T_SLOT_SIZE = 13, ZL_T_SLOT_COUNT = 14,
	ZL_T_POLICY = 15, ZL_T_SAMPLE_FORMAT = 16, ZL_T_CLOCK_ID = 17, ZL_T_SCHEMA_HASH = 18,
	ZL_T_FD_ROLE = 19, ZL_T_CODE = 20, ZL_T_REASON = 21, ZL_T_EVENT_KIND = 22,
	ZL_T_HEAD = 23, ZL_T_DROPPED = 24, ZL_T_WAKES = 25, ZL_T_LOST = 26, ZL_T_POPS = 27,
	ZL_T_UID = 28, ZL_T_VERBS = 29, ZL_T_EXPIRES_MS = 30, ZL_T_TOKEN_ID = 31,
	ZL_T_TAG_MAX = 31
};

enum zl_fd_role { ZL_FD_DATA = 1, ZL_FD_READER_PAGE = 2, ZL_FD_CAP_TOKEN = 3 };
/* EVENT_KIND values (ZL_EV_*): zl_ring.h mein, kyunki apps bhi dekhti hain */

struct zl_msg_hdr {
	uint16_t magic;
	uint8_t  ver;
	uint8_t  type;
	uint32_t req_id;     /* reply mein wahi; server events mein 0 */
	uint32_t len;        /* header ke baad TLV bytes */
	uint32_t n_fds;      /* is message ke saath kitne fds */
};
_Static_assert(sizeof(struct zl_msg_hdr) == 16, "16 bytes");

/* Parsed message: har tag ka "hai ya nahi" bit + value. Fixed size, malloc nahi. */
struct zl_msg {
	uint8_t  type;
	uint32_t req_id;
	uint32_t n_fds;
	uint32_t have;                     /* bit (tag) = ye tag aaya (tag 1..31) */
	uint32_t proto_min, proto_max, proto, features;
	uint32_t rate_hz, wait_mode, history;
	uint32_t reader_idx, slot_size, slot_count, policy, sample_format, clock_id;
	uint32_t code, event_kind;
	uint32_t uid, verbs, expires_ms;
	uint64_t token_id;
	uint64_t stream_id, schema_hash;
	uint64_t head, dropped, wakes, lost, pops;
	uint32_t n_fd_roles, fd_role[ZL_MAX_FD_ROLES];
	char     client_name[ZL_NAME_MAX + 1], server_name[ZL_NAME_MAX + 1], node[ZL_NAME_MAX + 1];
	char     reason[ZL_REASON_MAX + 1];
	uint16_t unknown_required;         /* parse -ENOTSUP de to kaunsa tag */
};
#define ZL_HAS(m, tag) (((m)->have >> (tag)) & 1u)

/* parse: 0, ya
 *  -EBADMSG  header/TLV ka size galat, magic galat, string mein NUL, value ka size galat, tag do baar
 *  -EPROTONOSUPPORT  ver alag
 *  -ENOTSUP  zaroori (non-optional) anjaan tag (m->unknown_required) ya anjaan message type */
int zl_msg_parse(const void *buf, size_t n, struct zl_msg *m);

/* Builder: fixed buffer mein message banao. Galti (jagah khatam) pe b->err set, baaki calls kuch nahi karti. */
struct zl_msg_builder {
	uint8_t  buf[ZL_MSG_MAX];
	size_t   len;
	int      err;
};
void zl_mb_init(struct zl_msg_builder *b, uint8_t type, uint32_t req_id, uint32_t n_fds);
void zl_mb_u32(struct zl_msg_builder *b, uint16_t tag, uint32_t v);
void zl_mb_u64(struct zl_msg_builder *b, uint16_t tag, uint64_t v);
void zl_mb_str(struct zl_msg_builder *b, uint16_t tag, const char *s);
void zl_mb_u32list(struct zl_msg_builder *b, uint16_t tag, const uint32_t *v, uint32_t n);
void zl_mb_raw(struct zl_msg_builder *b, uint16_t tag, const void *v, uint16_t len);   /* tests ke liye */
/* header ka len bharo; total bytes ya -EMSGSIZE */
long zl_mb_finish(struct zl_msg_builder *b);

/* socket I/O: SCM_RIGHTS ke saath. send: 0 ya -errno (MSG_DONTWAIT optional). */
int zl_msg_send(int sock, const void *buf, size_t n, const int *fds, int nfds, int dontwait);
/* recv: bytes (>0), 0 = EOF, ya -errno. fds MSG_CMSG_CLOEXEC ke saath; *nfds mein ginti.
 * -EMSGSIZE = message 4096 se bada (MSG_TRUNC) ya fds kate (MSG_CTRUNC): aaye fds band kiye ja chuke. */
int zl_msg_recv(int sock, void *buf, size_t cap, int *fds, int *nfds);

const char *zl_msg_type_name(int type);

#endif
