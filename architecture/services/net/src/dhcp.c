/* dhcp.c: DHCPv4 packet (RFC 2131/2132) banana aur padhna. Socket aur state machine zl_netd.c mein. */
#define _GNU_SOURCE
#include "zl_net.h"
#include <arpa/inet.h>
#include <errno.h>
#include <string.h>

#define MAGIC 0x63825363u
enum { O_PAD = 0, O_MASK = 1, O_ROUTER = 3, O_DNS = 6, O_HOSTNAME = 12, O_REQ_IP = 50, O_LEASE = 51, O_TYPE = 53, O_SERVER = 54,
       O_PARAMS = 55, O_T1 = 58, O_T2 = 59, O_CLIENT_ID = 61, O_END = 255 };

/* bootp header: 236 bytes, phir magic cookie, phir options */
#define HDR 236

static uint8_t *opt(uint8_t *p, uint8_t code, const void *d, uint8_t len) { *p++ = code; *p++ = len; memcpy(p, d, len); return p + len; }
static uint8_t *opt32(uint8_t *p, uint8_t code, uint32_t v) { return opt(p, code, &v, 4); }

int zl_dhcp_build(uint8_t *buf, size_t cap, const struct zl_dhcp_msg *m)
{
	if (cap < 548) return -ENOSPC;            /* sabse chhota DHCP packet (300) se bada, options ke liye */
	memset(buf, 0, 548);
	int server = m->type == ZL_DHCP_OFFER || m->type == ZL_DHCP_ACK || m->type == ZL_DHCP_NAK;
	buf[0] = server ? 2 : 1; buf[1] = 1; buf[2] = 6;               /* op, htype ethernet, hlen 6 */
	memcpy(buf + 4, &m->xid, 4);
	if (!server && (m->type == ZL_DHCP_DISCOVER || (m->type == ZL_DHCP_REQUEST && !m->ciaddr))) { buf[10] = 0x80; }   /* broadcast flag */
	memcpy(buf + 12, &m->ciaddr, 4);
	memcpy(buf + 16, &m->yiaddr, 4);
	memcpy(buf + 28, m->chaddr, 6);
	uint32_t mg = htonl(MAGIC); memcpy(buf + HDR, &mg, 4);
	uint8_t *p = buf + HDR + 4;
	p = opt(p, O_TYPE, &m->type, 1);
	if (server) {
		p = opt32(p, O_SERVER, m->server_id);
		if (m->type != ZL_DHCP_NAK) {
			if (m->lease_s) p = opt32(p, O_LEASE, htonl(m->lease_s));
			if (m->t1_s) p = opt32(p, O_T1, htonl(m->t1_s));
			if (m->t2_s) p = opt32(p, O_T2, htonl(m->t2_s));
			if (m->mask) p = opt32(p, O_MASK, m->mask);
			if (m->router) p = opt32(p, O_ROUTER, m->router);
			if (m->ndns) p = opt(p, O_DNS, m->dns, (uint8_t)(4 * m->ndns));
		}
	} else {
		uint8_t cid[7] = { 1 }; memcpy(cid + 1, m->chaddr, 6);
		p = opt(p, O_CLIENT_ID, cid, 7);
		if (m->req_ip) p = opt32(p, O_REQ_IP, m->req_ip);
		if (m->server_id) p = opt32(p, O_SERVER, m->server_id);
		static const uint8_t prm[] = { O_MASK, O_ROUTER, O_DNS, O_LEASE, O_T1, O_T2 };
		p = opt(p, O_PARAMS, prm, sizeof prm);
		p = opt(p, O_HOSTNAME, "zerolag", 7);
	}
	*p++ = O_END;
	size_t n = (size_t)(p - buf);
	return (int)(n < 300 ? 300 : n);          /* kuch purane servers 300 se chhota nahi lete */
}

int zl_dhcp_parse(const uint8_t *buf, size_t n, struct zl_dhcp_msg *m)
{
	memset(m, 0, sizeof *m);
	if (n < HDR + 5 || buf[1] != 1 || buf[2] != 6) return -EPROTO;
	uint32_t mg; memcpy(&mg, buf + HDR, 4);
	if (ntohl(mg) != MAGIC) return -EPROTO;
	m->op = buf[0];
	memcpy(&m->xid, buf + 4, 4); memcpy(&m->ciaddr, buf + 12, 4); memcpy(&m->yiaddr, buf + 16, 4); memcpy(m->chaddr, buf + 28, 6);
	const uint8_t *p = buf + HDR + 4, *end = buf + n;
	while (p < end) {
		uint8_t c = *p++;
		if (c == O_PAD) continue;
		if (c == O_END) break;
		if (p >= end) return -EPROTO;
		uint8_t l = *p++;
		if (p + l > end) return -EPROTO;              /* option bahar nikla: kharab packet */
		uint32_t v = 0; if (l >= 4) memcpy(&v, p, 4);
		switch (c) {
		case O_TYPE: if (l >= 1) m->type = p[0]; break;
		case O_MASK: if (l == 4) m->mask = v; break;
		case O_ROUTER: if (l >= 4) m->router = v; break;
		case O_DNS: for (int i = 0; i + 4 <= l && m->ndns < 3; i += 4) memcpy(&m->dns[m->ndns++], p + i, 4); break;
		case O_LEASE: if (l == 4) m->lease_s = ntohl(v); break;
		case O_T1: if (l == 4) m->t1_s = ntohl(v); break;
		case O_T2: if (l == 4) m->t2_s = ntohl(v); break;
		case O_SERVER: if (l == 4) m->server_id = v; break;
		case O_REQ_IP: if (l == 4) m->req_ip = v; break;
		}
		p += l;
	}
	return m->type ? 0 : -EPROTO;
}
