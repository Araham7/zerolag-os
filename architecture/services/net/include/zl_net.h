/* zl_net.h: zl-netd, ZeroLag ka chhota network manager (Layer 7 ke paas, housekeeping CPUs pe).
 * Abhi: wired/virtio/USB ethernet. Kernel se seedha rtnetlink (link, address, route), apna DHCPv4
 * client, DNS /run/zl/resolv.conf mein. WiFi (nl80211) aur Bluetooth aage, isi daemon mein.
 * RT CPUs pe kabhi nahi: network ka IRQ aur ye daemon housekeeping pe (irqaffinity, zl-init).
 *
 * Control socket (SOCK_SEQPACKET, /run/zl/net.sock), ek message = ek kaam:
 *   STATUS              -> halat (status file jaisa text)
 *   DOWN iface | UP iface | RENEW iface  -> "OK" ya "ERR why=..."
 */
#ifndef ZL_NET_H
#define ZL_NET_H
#include <stddef.h>
#include <stdint.h>

#define ZL_NET_SOCK    "/run/zl/net.sock"
#define ZL_NET_STATUS  "/run/zl/net"
#define ZL_NET_RESOLV  "/run/zl/resolv.conf"
#define ZL_NET_MAX_IF  8

/* ---- rtnetlink (src/nl.c) ---- */
struct zl_nl_link { int ifindex; char name[16]; unsigned flags; int carrier; unsigned type; uint8_t mac[6]; };
int zl_nl_open(unsigned groups);                       /* fd ya -errno; groups = RTMGRP_* (monitor) */
int zl_nl_links(int fd, struct zl_nl_link *out, int max);   /* dump, n ya -errno */
int zl_nl_link_set_up(int fd, int ifindex, int up);
int zl_nl_addr(int fd, int add, int ifindex, uint32_t ip, int prefix);   /* ip network order */
int zl_nl_default_route(int fd, int add, int ifindex, uint32_t gw, uint32_t metric);
int zl_nl_ifindex(const char *name);
/* monitor fd se ek batch padho: jis link ka flags/carrier badla uska callback */
int zl_nl_read_links(int fd, void (*cb)(void *ctx, const struct zl_nl_link *l, int deleted), void *ctx);
/* tests ke liye: veth jodi, aur ek link ko doosre process ke netns mein bhejo */
int zl_nl_veth(int fd, const char *a, const char *b);
int zl_nl_link_netns(int fd, int ifindex, int pid);

/* ---- DHCPv4 (src/dhcp.c) ---- */
#define ZL_DHCP_DISCOVER 1
#define ZL_DHCP_OFFER    2
#define ZL_DHCP_REQUEST  3
#define ZL_DHCP_DECLINE  4
#define ZL_DHCP_ACK      5
#define ZL_DHCP_NAK      6
#define ZL_DHCP_RELEASE  7
struct zl_dhcp_msg {           /* RFC 2131 ka parsed hissa (sab IPs network order) */
	uint8_t  op, type;
	uint32_t xid, ciaddr, yiaddr, server_id, mask, router, dns[3], lease_s, t1_s, t2_s, req_ip;
	int      ndns;
	uint8_t  chaddr[6];
};
/* packet banao: n bytes ya -errno. type DISCOVER/REQUEST/RELEASE (client), OFFER/ACK/NAK (server, tests) */
int zl_dhcp_build(uint8_t *buf, size_t cap, const struct zl_dhcp_msg *m);
int zl_dhcp_parse(const uint8_t *buf, size_t n, struct zl_dhcp_msg *m);

int zl_netd_main(int argc, char **argv);
/* zl-net CLI aur tests: control socket pe ek kaam, jawab out mein. 0 (OK), -EPERM/-ENOENT/-EIO ... */
int zl_net_cmd(const char *sock, const char *cmd, char *out, size_t cap);

#endif
