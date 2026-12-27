/* nl.c: rtnetlink, bina libnl. Har request ACK ke saath (NLM_F_ACK), error ho to -errno. */
#define _GNU_SOURCE
#include "zl_net.h"
#include <arpa/inet.h>
#include <errno.h>
#include <net/if.h>
#ifndef IFF_LOWER_UP
#define IFF_LOWER_UP 0x10000
#endif
#include <linux/netlink.h>
#include <linux/rtnetlink.h>
#include <linux/veth.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

static uint32_t g_seq = 1;

int zl_nl_open(unsigned groups)
{
	int fd = socket(AF_NETLINK, SOCK_RAW | SOCK_CLOEXEC, NETLINK_ROUTE);
	if (fd < 0) return -errno;
	struct sockaddr_nl sa = { .nl_family = AF_NETLINK, .nl_groups = groups };
	if (bind(fd, (struct sockaddr *)&sa, sizeof sa)) { int e = -errno; close(fd); return e; }
	return fd;
}

int zl_nl_ifindex(const char *name) { unsigned i = if_nametoindex(name); return i ? (int)i : -ENODEV; }

struct req { struct nlmsghdr h; union { struct ifinfomsg ifi; struct ifaddrmsg ifa; struct rtmsg rt; } u; char attrs[512]; };

static struct rtattr *add_attr(struct nlmsghdr *h, int type, const void *data, size_t len)
{
	struct rtattr *a = (struct rtattr *)((char *)h + NLMSG_ALIGN(h->nlmsg_len));
	a->rta_type = (unsigned short)type; a->rta_len = (unsigned short)RTA_LENGTH(len);
	if (len) memcpy(RTA_DATA(a), data, len);
	h->nlmsg_len = NLMSG_ALIGN(h->nlmsg_len) + RTA_ALIGN(a->rta_len);
	return a;
}
static void end_nest(struct nlmsghdr *h, struct rtattr *a) { a->rta_len = (unsigned short)((char *)h + h->nlmsg_len - (char *)a); }

/* bhejo aur ACK ka intezaar (doosre groups ke events beech mein aayein to chhodo) */
static int talk(int fd, struct nlmsghdr *h)
{
	int nfd = zl_nl_open(0);              /* request ke liye alag socket: monitor fd ke events mein na uljhe */
	if (nfd < 0) return nfd;
	(void)fd;
	h->nlmsg_seq = g_seq++; h->nlmsg_flags |= NLM_F_REQUEST | NLM_F_ACK;
	struct sockaddr_nl k = { .nl_family = AF_NETLINK };
	if (sendto(nfd, h, h->nlmsg_len, 0, (struct sockaddr *)&k, sizeof k) < 0) { int e = -errno; close(nfd); return e; }
	char buf[8192];
	for (;;) {
		ssize_t n = recv(nfd, buf, sizeof buf, 0);
		if (n < 0) { if (errno == EINTR) continue; int e = -errno; close(nfd); return e; }
		for (struct nlmsghdr *r = (void *)buf; NLMSG_OK(r, (unsigned)n); r = NLMSG_NEXT(r, n)) {
			if (r->nlmsg_seq != h->nlmsg_seq) continue;
			if (r->nlmsg_type == NLMSG_ERROR) { int e = ((struct nlmsgerr *)NLMSG_DATA(r))->error; close(nfd); return e; }
		}
	}
}

int zl_nl_link_set_up(int fd, int ifindex, int up)
{
	struct req q; memset(&q, 0, sizeof q);
	q.h.nlmsg_len = NLMSG_LENGTH(sizeof q.u.ifi); q.h.nlmsg_type = RTM_NEWLINK;
	q.u.ifi.ifi_family = AF_UNSPEC; q.u.ifi.ifi_index = ifindex;
	q.u.ifi.ifi_change = IFF_UP; q.u.ifi.ifi_flags = up ? IFF_UP : 0;
	return talk(fd, &q.h);
}

int zl_nl_addr(int fd, int add, int ifindex, uint32_t ip, int prefix)
{
	struct req q; memset(&q, 0, sizeof q);
	q.h.nlmsg_len = NLMSG_LENGTH(sizeof q.u.ifa); q.h.nlmsg_type = add ? RTM_NEWADDR : RTM_DELADDR;
	if (add) q.h.nlmsg_flags = NLM_F_CREATE | NLM_F_REPLACE;
	q.u.ifa.ifa_family = AF_INET; q.u.ifa.ifa_prefixlen = (unsigned char)prefix; q.u.ifa.ifa_index = (unsigned)ifindex;
	q.u.ifa.ifa_scope = RT_SCOPE_UNIVERSE;
	add_attr(&q.h, IFA_LOCAL, &ip, 4);
	add_attr(&q.h, IFA_ADDRESS, &ip, 4);
	if (prefix < 31) {
		uint32_t m = prefix ? htonl(~0u << (32 - prefix)) : 0, b = (ip & m) | ~m;
		add_attr(&q.h, IFA_BROADCAST, &b, 4);
	}
	return talk(fd, &q.h);
}

int zl_nl_default_route(int fd, int add, int ifindex, uint32_t gw, uint32_t metric)
{
	struct req q; memset(&q, 0, sizeof q);
	q.h.nlmsg_len = NLMSG_LENGTH(sizeof q.u.rt); q.h.nlmsg_type = add ? RTM_NEWROUTE : RTM_DELROUTE;
	if (add) q.h.nlmsg_flags = NLM_F_CREATE | NLM_F_REPLACE;
	q.u.rt.rtm_family = AF_INET; q.u.rt.rtm_table = RT_TABLE_MAIN; q.u.rt.rtm_protocol = RTPROT_DHCP;
	q.u.rt.rtm_scope = RT_SCOPE_UNIVERSE; q.u.rt.rtm_type = RTN_UNICAST;
	add_attr(&q.h, RTA_GATEWAY, &gw, 4);
	add_attr(&q.h, RTA_OIF, &ifindex, 4);
	add_attr(&q.h, RTA_PRIORITY, &metric, 4);
	return talk(fd, &q.h);
}

static void parse_link(struct nlmsghdr *r, struct zl_nl_link *l)
{
	struct ifinfomsg *ifi = NLMSG_DATA(r);
	memset(l, 0, sizeof *l);
	l->ifindex = ifi->ifi_index; l->flags = ifi->ifi_flags; l->type = ifi->ifi_type;
	l->carrier = !!(ifi->ifi_flags & IFF_LOWER_UP);
	int len = (int)IFLA_PAYLOAD(r);
	for (struct rtattr *a = IFLA_RTA(ifi); RTA_OK(a, len); a = RTA_NEXT(a, len)) {
		if (a->rta_type == IFLA_IFNAME) { strncpy(l->name, RTA_DATA(a), sizeof l->name - 1); }
		else if (a->rta_type == IFLA_ADDRESS && RTA_PAYLOAD(a) == 6) memcpy(l->mac, RTA_DATA(a), 6);
	}
}

int zl_nl_links(int fd, struct zl_nl_link *out, int max)
{
	(void)fd;
	int nfd = zl_nl_open(0);
	if (nfd < 0) return nfd;
	struct req q; memset(&q, 0, sizeof q);
	q.h.nlmsg_len = NLMSG_LENGTH(sizeof q.u.ifi); q.h.nlmsg_type = RTM_GETLINK;
	q.h.nlmsg_flags = NLM_F_REQUEST | NLM_F_DUMP; q.h.nlmsg_seq = g_seq++;
	q.u.ifi.ifi_family = AF_UNSPEC;
	if (send(nfd, &q, q.h.nlmsg_len, 0) < 0) { int e = -errno; close(nfd); return e; }
	char buf[16384]; int c = 0;
	for (;;) {
		ssize_t n = recv(nfd, buf, sizeof buf, 0);
		if (n < 0) { if (errno == EINTR) continue; int e = -errno; close(nfd); return e; }
		for (struct nlmsghdr *r = (void *)buf; NLMSG_OK(r, (unsigned)n); r = NLMSG_NEXT(r, n)) {
			if (r->nlmsg_type == NLMSG_DONE) { close(nfd); return c; }
			if (r->nlmsg_type == NLMSG_ERROR) { int e = ((struct nlmsgerr *)NLMSG_DATA(r))->error; close(nfd); return e ? e : c; }
			if (r->nlmsg_type == RTM_NEWLINK && c < max) parse_link(r, &out[c++]);
		}
	}
}

int zl_nl_read_links(int fd, void (*cb)(void *ctx, const struct zl_nl_link *l, int deleted), void *ctx)
{
	char buf[16384];
	ssize_t n = recv(fd, buf, sizeof buf, MSG_DONTWAIT);
	if (n < 0) return errno == EAGAIN ? 0 : -errno;
	int c = 0;
	for (struct nlmsghdr *r = (void *)buf; NLMSG_OK(r, (unsigned)n); r = NLMSG_NEXT(r, n)) {
		if (r->nlmsg_type != RTM_NEWLINK && r->nlmsg_type != RTM_DELLINK) continue;
		struct zl_nl_link l; parse_link(r, &l);
		cb(ctx, &l, r->nlmsg_type == RTM_DELLINK); c++;
	}
	return c;
}

int zl_nl_veth(int fd, const char *a, const char *b)
{
	struct req q; memset(&q, 0, sizeof q);
	q.h.nlmsg_len = NLMSG_LENGTH(sizeof q.u.ifi); q.h.nlmsg_type = RTM_NEWLINK;
	q.h.nlmsg_flags = NLM_F_CREATE | NLM_F_EXCL;
	q.u.ifi.ifi_family = AF_UNSPEC;
	add_attr(&q.h, IFLA_IFNAME, a, strlen(a) + 1);
	struct rtattr *li = add_attr(&q.h, IFLA_LINKINFO, NULL, 0);
	add_attr(&q.h, IFLA_INFO_KIND, "veth", 4);
	struct rtattr *data = add_attr(&q.h, IFLA_INFO_DATA, NULL, 0);
	struct rtattr *peer = add_attr(&q.h, VETH_INFO_PEER, NULL, 0);
	struct ifinfomsg pi; memset(&pi, 0, sizeof pi); pi.ifi_family = AF_UNSPEC;
	memcpy((char *)&q.h + q.h.nlmsg_len, &pi, sizeof pi); q.h.nlmsg_len += NLMSG_ALIGN(sizeof pi);
	add_attr(&q.h, IFLA_IFNAME, b, strlen(b) + 1);
	end_nest(&q.h, peer); end_nest(&q.h, data); end_nest(&q.h, li);
	return talk(fd, &q.h);
}

int zl_nl_link_netns(int fd, int ifindex, int pid)
{
	struct req q; memset(&q, 0, sizeof q);
	q.h.nlmsg_len = NLMSG_LENGTH(sizeof q.u.ifi); q.h.nlmsg_type = RTM_NEWLINK;
	q.u.ifi.ifi_family = AF_UNSPEC; q.u.ifi.ifi_index = ifindex;
	uint32_t p = (uint32_t)pid;
	add_attr(&q.h, IFLA_NET_NS_PID, &p, 4);
	return talk(fd, &q.h);
}
