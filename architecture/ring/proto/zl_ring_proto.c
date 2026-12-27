/* zl_ring_proto.c: TLV parser/builder aur SCM_RIGHTS ke saath send/recv. Spec: zl_ring_proto.h */
#define _GNU_SOURCE
#include "zl_ring_proto.h"
#include <errno.h>
#include <string.h>
#include <unistd.h>
#include <sys/socket.h>

enum { K_U32 = 1, K_U64, K_STR, K_U32LIST };
static const struct { uint8_t kind; uint16_t max; } tag_info[ZL_T_TAG_MAX + 1] = {
	[ZL_T_PROTO_MIN] = { K_U32, 4 }, [ZL_T_PROTO_MAX] = { K_U32, 4 }, [ZL_T_PROTO] = { K_U32, 4 },
	[ZL_T_CLIENT_NAME] = { K_STR, ZL_NAME_MAX }, [ZL_T_SERVER_NAME] = { K_STR, ZL_NAME_MAX },
	[ZL_T_FEATURES] = { K_U32, 4 }, [ZL_T_NODE] = { K_STR, ZL_NAME_MAX },
	[ZL_T_RATE_HZ] = { K_U32, 4 }, [ZL_T_WAIT_MODE] = { K_U32, 4 }, [ZL_T_HISTORY] = { K_U32, 4 },
	[ZL_T_STREAM_ID] = { K_U64, 8 }, [ZL_T_READER_IDX] = { K_U32, 4 }, [ZL_T_SLOT_SIZE] = { K_U32, 4 },
	[ZL_T_SLOT_COUNT] = { K_U32, 4 }, [ZL_T_POLICY] = { K_U32, 4 }, [ZL_T_SAMPLE_FORMAT] = { K_U32, 4 },
	[ZL_T_CLOCK_ID] = { K_U32, 4 }, [ZL_T_SCHEMA_HASH] = { K_U64, 8 },
	[ZL_T_FD_ROLE] = { K_U32LIST, 4 * ZL_MAX_FD_ROLES }, [ZL_T_CODE] = { K_U32, 4 },
	[ZL_T_REASON] = { K_STR, ZL_REASON_MAX }, [ZL_T_EVENT_KIND] = { K_U32, 4 },
	[ZL_T_HEAD] = { K_U64, 8 }, [ZL_T_DROPPED] = { K_U64, 8 }, [ZL_T_WAKES] = { K_U64, 8 },
	[ZL_T_LOST] = { K_U64, 8 }, [ZL_T_POPS] = { K_U64, 8 },
	[ZL_T_UID] = { K_U32, 4 }, [ZL_T_VERBS] = { K_U32, 4 }, [ZL_T_EXPIRES_MS] = { K_U32, 4 },
	[ZL_T_TOKEN_ID] = { K_U64, 8 },
};

static uint32_t rd32(const uint8_t *p) { uint32_t v; memcpy(&v, p, 4); return v; }
static uint64_t rd64(const uint8_t *p) { uint64_t v; memcpy(&v, p, 8); return v; }

static void *field(struct zl_msg *m, uint16_t tag)
{
	switch (tag) {
	case ZL_T_PROTO_MIN: return &m->proto_min;   case ZL_T_PROTO_MAX: return &m->proto_max;
	case ZL_T_PROTO: return &m->proto;           case ZL_T_FEATURES: return &m->features;
	case ZL_T_RATE_HZ: return &m->rate_hz;       case ZL_T_WAIT_MODE: return &m->wait_mode;
	case ZL_T_HISTORY: return &m->history;       case ZL_T_READER_IDX: return &m->reader_idx;
	case ZL_T_SLOT_SIZE: return &m->slot_size;   case ZL_T_SLOT_COUNT: return &m->slot_count;
	case ZL_T_POLICY: return &m->policy;         case ZL_T_SAMPLE_FORMAT: return &m->sample_format;
	case ZL_T_CLOCK_ID: return &m->clock_id;     case ZL_T_CODE: return &m->code;
	case ZL_T_EVENT_KIND: return &m->event_kind;
	case ZL_T_STREAM_ID: return &m->stream_id;   case ZL_T_SCHEMA_HASH: return &m->schema_hash;
	case ZL_T_HEAD: return &m->head;             case ZL_T_DROPPED: return &m->dropped;
	case ZL_T_WAKES: return &m->wakes;           case ZL_T_LOST: return &m->lost;
	case ZL_T_POPS: return &m->pops;
	case ZL_T_UID: return &m->uid;               case ZL_T_VERBS: return &m->verbs;
	case ZL_T_EXPIRES_MS: return &m->expires_ms; case ZL_T_TOKEN_ID: return &m->token_id;
	case ZL_T_CLIENT_NAME: return m->client_name; case ZL_T_SERVER_NAME: return m->server_name;
	case ZL_T_NODE: return m->node;              case ZL_T_REASON: return m->reason;
	}
	return NULL;
}

int zl_msg_parse(const void *buf, size_t n, struct zl_msg *m)
{
	memset(m, 0, sizeof(*m));
	const uint8_t *p = buf;
	if (n < sizeof(struct zl_msg_hdr) || n > ZL_MSG_MAX) return -EBADMSG;
	struct zl_msg_hdr h;
	memcpy(&h, p, sizeof h);
	if (h.magic != ZL_PROTO_MAGIC) return -EBADMSG;
	if (h.ver != ZL_PROTO_VER) return -EPROTONOSUPPORT;
	if (h.len != n - sizeof h) return -EBADMSG;            /* header ka len aur aaye bytes milne chahiye */
	if (h.n_fds > ZL_MSG_MAX_FDS) return -EBADMSG;
	m->type = h.type; m->req_id = h.req_id; m->n_fds = h.n_fds;
	size_t off = sizeof h;
	while (off < n) {
		if (n - off < 4) return -EBADMSG;
		uint16_t tag, len;
		memcpy(&tag, p + off, 2); memcpy(&len, p + off + 2, 2);
		off += 4;
		if (len > n - off) return -EBADMSG;
		const uint8_t *v = p + off;
		size_t adv = ((size_t)len + 3) & ~(size_t)3;
		if (adv > n - off) return -EBADMSG;                  /* padding bhi andar honi chahiye */
		off += adv;
		uint16_t t = tag & ~ZL_TAG_OPTIONAL;
		if (t == 0 || t > ZL_T_TAG_MAX || !tag_info[t].kind) {
			if (tag & ZL_TAG_OPTIONAL) continue;               /* naya optional tag: purana client ignore kare */
			m->unknown_required = tag;
			return -ENOTSUP;
		}
		if (ZL_HAS(m, t)) return -EBADMSG;                   /* ek tag do baar */
		m->have |= 1u << t;
		void *f = field(m, t);
		switch (tag_info[t].kind) {
		case K_U32: if (len != 4) return -EBADMSG; *(uint32_t *)f = rd32(v); break;
		case K_U64: if (len != 8) return -EBADMSG; *(uint64_t *)f = rd64(v); break;
		case K_STR:
			if (len == 0 || len > tag_info[t].max) return -EBADMSG;
			if (memchr(v, 0, len)) return -EBADMSG;          /* strings NUL ke bina aati hain */
			memcpy(f, v, len); ((char *)f)[len] = 0;
			break;
		case K_U32LIST:
			if (len % 4 || len > tag_info[t].max) return -EBADMSG;
			m->n_fd_roles = len / 4;
			for (uint32_t i = 0; i < m->n_fd_roles; i++) m->fd_role[i] = rd32(v + 4 * i);
			break;
		}
	}
	if (m->type == 0 || m->type > ZL_MSG_TYPE_MAX) return -ENOTSUP;
	return 0;
}

void zl_mb_init(struct zl_msg_builder *b, uint8_t type, uint32_t req_id, uint32_t n_fds)
{
	struct zl_msg_hdr h = { ZL_PROTO_MAGIC, ZL_PROTO_VER, type, req_id, 0, n_fds };
	memcpy(b->buf, &h, sizeof h);
	b->len = sizeof h; b->err = 0;
}

void zl_mb_raw(struct zl_msg_builder *b, uint16_t tag, const void *v, uint16_t len)
{
	size_t adv = ((size_t)len + 3) & ~(size_t)3;
	if (b->err || b->len + 4 + adv > ZL_MSG_MAX) { b->err = -EMSGSIZE; return; }
	memcpy(b->buf + b->len, &tag, 2); memcpy(b->buf + b->len + 2, &len, 2);
	memcpy(b->buf + b->len + 4, v, len);
	memset(b->buf + b->len + 4 + len, 0, adv - len);
	b->len += 4 + adv;
}
void zl_mb_u32(struct zl_msg_builder *b, uint16_t tag, uint32_t v) { zl_mb_raw(b, tag, &v, 4); }
void zl_mb_u64(struct zl_msg_builder *b, uint16_t tag, uint64_t v) { zl_mb_raw(b, tag, &v, 8); }
void zl_mb_str(struct zl_msg_builder *b, uint16_t tag, const char *s)
{
	size_t l = strlen(s);
	if (l == 0 || l > ZL_REASON_MAX) { b->err = -EINVAL; return; }
	zl_mb_raw(b, tag, s, (uint16_t)l);
}
void zl_mb_u32list(struct zl_msg_builder *b, uint16_t tag, const uint32_t *v, uint32_t n)
{
	if (n > ZL_MAX_FD_ROLES) { b->err = -EINVAL; return; }
	zl_mb_raw(b, tag, v, (uint16_t)(4 * n));
}
long zl_mb_finish(struct zl_msg_builder *b)
{
	if (b->err) return b->err;
	uint32_t l = (uint32_t)(b->len - sizeof(struct zl_msg_hdr));
	memcpy(b->buf + offsetof(struct zl_msg_hdr, len), &l, 4);
	return (long)b->len;
}

int zl_msg_send(int sock, const void *buf, size_t n, const int *fds, int nfds, int dontwait)
{
	if (nfds < 0 || nfds > ZL_MSG_MAX_FDS) return -EINVAL;
	struct iovec iov = { (void *)buf, n };
	union { char b[CMSG_SPACE(sizeof(int) * ZL_MSG_MAX_FDS)]; struct cmsghdr a; } cb;
	struct msghdr mh = { .msg_iov = &iov, .msg_iovlen = 1 };
	if (nfds) {
		mh.msg_control = cb.b; mh.msg_controllen = CMSG_SPACE(sizeof(int) * nfds);
		struct cmsghdr *c = CMSG_FIRSTHDR(&mh);
		c->cmsg_level = SOL_SOCKET; c->cmsg_type = SCM_RIGHTS; c->cmsg_len = CMSG_LEN(sizeof(int) * nfds);
		memcpy(CMSG_DATA(c), fds, sizeof(int) * nfds);
	}
	ssize_t r;
	do r = sendmsg(sock, &mh, MSG_NOSIGNAL | (dontwait ? MSG_DONTWAIT : 0)); while (r < 0 && errno == EINTR);
	if (r < 0) return -errno;
	return (size_t)r == n ? 0 : -EIO;
}

int zl_msg_recv(int sock, void *buf, size_t cap, int *fds, int *nfds)
{
	struct iovec iov = { buf, cap };
	union { char b[CMSG_SPACE(sizeof(int) * ZL_MSG_MAX_FDS)]; struct cmsghdr a; } cb;
	struct msghdr mh = { .msg_iov = &iov, .msg_iovlen = 1, .msg_control = cb.b, .msg_controllen = sizeof cb.b };
	*nfds = 0;
	ssize_t r;
	do r = recvmsg(sock, &mh, MSG_CMSG_CLOEXEC); while (r < 0 && errno == EINTR);
	if (r < 0) return -errno;
	int got = 0;
	for (struct cmsghdr *c = CMSG_FIRSTHDR(&mh); c; c = CMSG_NXTHDR(&mh, c)) {
		if (c->cmsg_level != SOL_SOCKET || c->cmsg_type != SCM_RIGHTS) continue;
		int k = (int)((c->cmsg_len - CMSG_LEN(0)) / sizeof(int));
		int tmp[ZL_MSG_MAX_FDS * 2];
		if (k > (int)(sizeof tmp / sizeof tmp[0])) k = sizeof tmp / sizeof tmp[0];
		memcpy(tmp, CMSG_DATA(c), sizeof(int) * k);
		for (int i = 0; i < k; i++) {
			if (got < ZL_MSG_MAX_FDS) fds[got++] = tmp[i];
			else close(tmp[i]);                              /* zyada fds: band */
		}
	}
	if (mh.msg_flags & (MSG_TRUNC | MSG_CTRUNC)) {
		for (int i = 0; i < got; i++) close(fds[i]);
		return -EMSGSIZE;
	}
	*nfds = got;
	return (int)r;
}

const char *zl_msg_type_name(int t)
{
	static const char *n[] = { "?", "HELLO", "HELLO_ACK", "OPEN", "OPEN_ACK", "START", "START_ACK", "CLOSE",
	                           "CLOSE_ACK", "STATS_REQ", "STATS", "PING", "PONG", "EVENT", "ERROR",
	                           "CAP_REQ", "CAP_GRANT", "CAP_VERIFY", "CAP_OK", "CAP_REVOKE", "CAP_REVOKE_ACK" };
	return (t > 0 && t <= ZL_MSG_TYPE_MAX) ? n[t] : "?";
}
