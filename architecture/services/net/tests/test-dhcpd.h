/* test-dhcpd.h: tests ka chhota DHCP server (sirf tests, header-only). Ek client, ek pool IP. */
#ifndef TEST_DHCPD_H
#define TEST_DHCPD_H
#include "zl_net.h"
#include <arpa/inet.h>
#include <netinet/in.h>
#include <string.h>
#include <sys/socket.h>
static uint32_t A(const char *s) { uint32_t a; inet_pton(AF_INET, s, &a); return a; }
static struct { uint32_t pool, lease; int mute; unsigned disc, req_b, req_u, naks, acks; uint32_t last_hint; } S;
static void server_reply(int s, const struct zl_dhcp_msg *q, int type, uint32_t yi)
{
	struct zl_dhcp_msg r; memset(&r, 0, sizeof r);
	r.type = (uint8_t)type; r.xid = q->xid; memcpy(r.chaddr, q->chaddr, 6); r.yiaddr = yi; r.server_id = A("10.9.0.1");
	if (type != ZL_DHCP_NAK) { r.lease_s = S.lease; r.mask = A("255.255.255.0"); r.router = A("10.9.0.1"); r.dns[0] = A("10.9.0.53"); r.ndns = 1; }
	uint8_t b[600]; int n = zl_dhcp_build(b, sizeof b, &r);
	struct sockaddr_in to = { .sin_family = AF_INET, .sin_port = htons(68), .sin_addr.s_addr = q->ciaddr ? q->ciaddr : INADDR_BROADCAST };
	sendto(s, b, (size_t)n, 0, (struct sockaddr *)&to, sizeof to);
}

/* port 67 socket ifname pe */
static int dhcpd_open(const char *ifn)
{
	int s = socket(AF_INET, SOCK_DGRAM, 0), one = 1;
	setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one); setsockopt(s, SOL_SOCKET, SO_BROADCAST, &one, sizeof one);
	setsockopt(s, SOL_SOCKET, SO_BINDTODEVICE, ifn, (socklen_t)strlen(ifn) + 1); setsockopt(s, IPPROTO_IP, IP_PKTINFO, &one, sizeof one);
	struct sockaddr_in a = { .sin_family = AF_INET, .sin_port = htons(67) }; bind(s, (struct sockaddr *)&a, sizeof a);
	S.pool = A("10.9.0.100"); S.lease = 6;
	return s;
}
static void dhcpd_handle(int s)
{
	uint8_t b[1500]; char cb[128]; struct iovec iov = { b, sizeof b };
	struct msghdr mh = { .msg_iov = &iov, .msg_iovlen = 1, .msg_control = cb, .msg_controllen = sizeof cb };
	ssize_t n = recvmsg(s, &mh, 0); struct zl_dhcp_msg q;
	uint32_t dst = 0;
	for (struct cmsghdr *cm = CMSG_FIRSTHDR(&mh); cm; cm = CMSG_NXTHDR(&mh, cm))
		if (cm->cmsg_level == IPPROTO_IP && cm->cmsg_type == IP_PKTINFO) dst = ((struct in_pktinfo *)CMSG_DATA(cm))->ipi_addr.s_addr;
	if (n <= 0 || zl_dhcp_parse(b, (size_t)n, &q) || S.mute) return;
	if (q.type == ZL_DHCP_DISCOVER) { S.disc++; S.last_hint = q.req_ip; server_reply(s, &q, ZL_DHCP_OFFER, S.pool); }
	else if (q.type == ZL_DHCP_REQUEST) {
		if (dst == INADDR_BROADCAST) S.req_b++; else S.req_u++;
		uint32_t want = q.req_ip ? q.req_ip : q.ciaddr;
		if (want == S.pool) { S.acks++; server_reply(s, &q, ZL_DHCP_ACK, S.pool); }
		else { S.naks++; server_reply(s, &q, ZL_DHCP_NAK, 0); }
	}
}
static int echo_open(const char *ip)
{
	int e = socket(AF_INET, SOCK_DGRAM, 0);
	struct sockaddr_in ea = { .sin_family = AF_INET, .sin_port = htons(7), .sin_addr.s_addr = A(ip) }; bind(e, (struct sockaddr *)&ea, sizeof ea);
	return e;
}
static void echo_handle(int e) { char b[64]; struct sockaddr_in f; socklen_t fl = sizeof f; ssize_t n = recvfrom(e, b, sizeof b, 0, (struct sockaddr *)&f, &fl); if (n > 0) sendto(e, b, (size_t)n, 0, (struct sockaddr *)&f, fl); }
#endif
