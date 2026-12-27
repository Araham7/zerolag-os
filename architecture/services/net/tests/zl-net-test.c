/* zl-net-test: zl-netd ka test. Apna network namespace, veth jodi zl0 <-> zl1. zl1 ek bachche process
 * ke alag namespace mein, jahan test ka chhota DHCP server (10.9.0.1) aur UDP echo chalte hain. zl-netd
 * sirf zl0 sambhalta hai. Root chahiye (namespace, veth). Exit code = FAIL ki ginti.
 * "require": namespace/veth na ban sake to FAIL (QEMU), warna SKIP.
 */
#define _GNU_SOURCE
#pragma GCC diagnostic ignored "-Wunused-result"   /* test ke pipe write/read */
#include "zl_net.h"
#include <arpa/inet.h>
#include <errno.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#include <poll.h>
#include <sched.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static const char *SOCK = "/tmp/zl-nt.sock", *ST = "/tmp/zl-nt.status", *RES = "/tmp/zl-nt.resolv";
static int fails, ctl[2]; static pid_t srv, netd;
#define CHECK(c, ...) do { if (!(c)) { printf("    FAIL: " __VA_ARGS__); printf("  (line %d)\n", __LINE__); return 1; } } while (0)
static void result(const char *name, int bad) { printf("%s %s\n", bad ? "FAIL" : "PASS", name); fails += bad; fflush(stdout); }
static void msleep(int ms) { struct timespec ts = { ms / 1000, (long)(ms % 1000) * 1000000L }; nanosleep(&ts, NULL); }
static uint32_t A(const char *s) { uint32_t a; inet_pton(AF_INET, s, &a); return a; }

/* ================= test ka DHCP server (bachcha, apna namespace) ================= */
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
static void server(void)
{
	char c; if (read(ctl[1], &c, 1) != 1) _exit(1);          /* parent zl1 ko yahan bhej de */
	int nl = zl_nl_open(0), lo = zl_nl_ifindex("lo"), i1 = zl_nl_ifindex("zl1");
	zl_nl_link_set_up(nl, lo, 1); zl_nl_link_set_up(nl, i1, 1); zl_nl_addr(nl, 1, i1, A("10.9.0.1"), 24);
	int s = socket(AF_INET, SOCK_DGRAM, 0), one = 1;
	setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one); setsockopt(s, SOL_SOCKET, SO_BROADCAST, &one, sizeof one);
	setsockopt(s, SOL_SOCKET, SO_BINDTODEVICE, "zl1", 4); setsockopt(s, IPPROTO_IP, IP_PKTINFO, &one, sizeof one);
	struct sockaddr_in a = { .sin_family = AF_INET, .sin_port = htons(67) }; bind(s, (struct sockaddr *)&a, sizeof a);
	int e = socket(AF_INET, SOCK_DGRAM, 0);
	struct sockaddr_in ea = { .sin_family = AF_INET, .sin_port = htons(7), .sin_addr.s_addr = A("10.9.0.1") }; bind(e, (struct sockaddr *)&ea, sizeof ea);
	S.pool = A("10.9.0.100"); S.lease = 6;
	write(ctl[1], "r", 1);
	for (;;) {
		struct pollfd pf[3] = { { s, POLLIN, 0 }, { e, POLLIN, 0 }, { ctl[1], POLLIN, 0 } };
		poll(pf, 3, -1);
		if (pf[0].revents & POLLIN) {
			uint8_t b[1500]; char cb[128]; struct iovec iov = { b, sizeof b };
			struct msghdr mh = { .msg_iov = &iov, .msg_iovlen = 1, .msg_control = cb, .msg_controllen = sizeof cb };
			ssize_t n = recvmsg(s, &mh, 0); struct zl_dhcp_msg q;
			uint32_t dst = 0;
			for (struct cmsghdr *cm = CMSG_FIRSTHDR(&mh); cm; cm = CMSG_NXTHDR(&mh, cm))
				if (cm->cmsg_level == IPPROTO_IP && cm->cmsg_type == IP_PKTINFO) dst = ((struct in_pktinfo *)CMSG_DATA(cm))->ipi_addr.s_addr;
			if (n > 0 && !zl_dhcp_parse(b, (size_t)n, &q) && !S.mute) {
				if (q.type == ZL_DHCP_DISCOVER) { S.disc++; S.last_hint = q.req_ip; server_reply(s, &q, ZL_DHCP_OFFER, S.pool); }
				else if (q.type == ZL_DHCP_REQUEST) {
					if (dst == INADDR_BROADCAST) S.req_b++; else S.req_u++;
					uint32_t want = q.req_ip ? q.req_ip : q.ciaddr;
					if (want == S.pool) { S.acks++; server_reply(s, &q, ZL_DHCP_ACK, S.pool); }
					else { S.naks++; server_reply(s, &q, ZL_DHCP_NAK, 0); }
				}
			}
		}
		if (pf[1].revents & POLLIN) { char b[64]; struct sockaddr_in f; socklen_t fl = sizeof f; ssize_t n = recvfrom(e, b, sizeof b, 0, (struct sockaddr *)&f, &fl); if (n > 0) sendto(e, b, (size_t)n, 0, (struct sockaddr *)&f, fl); }
		if (pf[2].revents & POLLIN) {
			char m[32]; ssize_t n = read(ctl[1], m, sizeof m - 1); if (n <= 0) _exit(0); m[n] = 0;
			if (!strcmp(m, "down")) zl_nl_link_set_up(nl, i1, 0);
			else if (!strcmp(m, "up")) zl_nl_link_set_up(nl, i1, 1);
			else if (!strcmp(m, "mute")) S.mute = 1;
			else if (!strcmp(m, "unmute")) S.mute = 0;
			else if (!strncmp(m, "pool ", 5)) S.pool = A(m + 5);
			char r[160]; int l = snprintf(r, sizeof r, "disc %u req_b %u req_u %u naks %u acks %u hint %08x", S.disc, S.req_b, S.req_u, S.naks, S.acks, S.last_hint);
			write(ctl[1], r, (size_t)l);
		}
	}
}
static void srv_cmd(const char *c, char *out, size_t cap) { write(ctl[0], c, strlen(c)); ssize_t n = read(ctl[0], out, cap - 1); out[n > 0 ? n : 0] = 0; }
static unsigned srv_stat(const char *k) { char o[160]; srv_cmd("stat", o, sizeof o); char *p = strstr(o, k); return p ? (unsigned)strtoul(p + strlen(k) + 1, NULL, 10) : 0; }

/* ================= zl-netd aur halat ================= */
static pid_t start_netd(int argc, char **extra)
{
	unlink(ST);
	pid_t p = fork();
	if (!p) {
		char *av[16] = { "zl-netd", "--sock", (char *)SOCK, "--status", (char *)ST, "--resolv", (char *)RES };
		int n = 7; for (int i = 0; i < argc; i++) av[n++] = extra[i]; av[n] = NULL;
		_exit(zl_netd_main(n, av));
	}
	for (int i = 0; i < 300 && access(ST, F_OK); i++) msleep(10);
	return p;
}
static int stop(pid_t *p, int sig) { if (!*p) return -1; kill(*p, sig); int st; waitpid(*p, &st, 0); *p = 0; return WIFEXITED(st) ? WEXITSTATUS(st) : -1; }
static int line(const char *ifn, char *o, size_t cap)
{
	char b[4096]; if (zl_net_cmd(SOCK, "STATUS", b, sizeof b)) return -1;
	char key[32]; snprintf(key, sizeof key, "iface %s ", ifn);
	char *p = strstr(b, key); if (!p) return -1;
	char *e = strchr(p, '\n'); size_t l = e ? (size_t)(e - p) : strlen(p); if (l >= cap) l = cap - 1;
	memcpy(o, p, l); o[l] = 0; return 0;
}
static long fld(const char *ifn, const char *k) { char l[1024]; if (line(ifn, l, sizeof l)) return -1; char key[40]; snprintf(key, sizeof key, " %s ", k); char *p = strstr(l, key); return p ? atol(p + strlen(key)) : -1; }
static int has(const char *ifn, const char *s) { char l[1024]; return !line(ifn, l, sizeof l) && strstr(l, s); }
static int wait_for(const char *ifn, const char *s, int ms) { for (int i = 0; i < ms / 50; i++) { if (has(ifn, s)) return 1; msleep(50); } return 0; }
/* kernel mein sach mein address hai? */
static int kernel_ip(const char *ifn, const char *ip)
{
	struct ifaddrs *ia, *p; int found = 0;
	if (getifaddrs(&ia)) return 0;
	for (p = ia; p; p = p->ifa_next) {
		if (!p->ifa_addr || p->ifa_addr->sa_family != AF_INET || strcmp(p->ifa_name, ifn)) continue;
		char b[16]; inet_ntop(AF_INET, &((struct sockaddr_in *)p->ifa_addr)->sin_addr, b, sizeof b);
		if (!ip || !strcmp(b, ip)) found = 1;
	}
	freeifaddrs(ia); return found;
}
static int kernel_gw(const char *ifn, const char *gw)
{
	FILE *f = fopen("/proc/net/route", "r"); if (!f) return 0;
	char l[256], ifc[16]; unsigned dst, g; int found = 0;
	while (fgets(l, sizeof l, f)) if (sscanf(l, "%15s %x %x", ifc, &dst, &g) == 3 && !strcmp(ifc, ifn) && dst == 0 && g == A(gw)) found = 1;
	fclose(f); return found;
}

/* ================= tests ================= */
static int t_lease(void)
{
	int ok = wait_for("zl0", "state bound", 5000);
	char l[1024] = ""; line("zl0", l, sizeof l);
	char r[256] = ""; FILE *f = fopen(RES, "r"); if (f) { size_t n = fread(r, 1, sizeof r - 1, f); r[n] = 0; fclose(f); }
	printf("    %s\n    kernel: ip %s, default route %s; resolv: %s\n", l, kernel_ip("zl0", "10.9.0.100") ? "10.9.0.100" : "nahi",
	       kernel_gw("zl0", "10.9.0.1") ? "via 10.9.0.1" : "nahi", strstr(r, "nameserver 10.9.0.53") ? "nameserver 10.9.0.53" : "nahi");
	CHECK(ok && has("zl0", "ip 10.9.0.100/24") && has("zl0", "gw 10.9.0.1") && kernel_ip("zl0", "10.9.0.100") && kernel_gw("zl0", "10.9.0.1")
	      && strstr(r, "nameserver 10.9.0.53"), "lease\n");
	return 0;
}
static int t_path(void)
{
	int s = socket(AF_INET, SOCK_DGRAM, 0); struct sockaddr_in to = { .sin_family = AF_INET, .sin_port = htons(7), .sin_addr.s_addr = A("10.9.0.1") };
	struct timeval tv = { 1, 0 }; setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
	int got = 0;
	for (int i = 0; i < 10; i++) { char b[16]; sendto(s, "zl", 2, 0, (struct sockaddr *)&to, sizeof to); if (recv(s, b, sizeof b, 0) == 2) got++; }
	close(s);
	printf("    10.9.0.1 pe UDP echo: 10 mein %d jawab\n", got);
	CHECK(got == 10, "raasta\n");
	return 0;
}
static int t_renew(void)
{
	unsigned u0 = srv_stat("req_u");
	int ok = 0; for (int i = 0; i < 100 && !ok; i++) { ok = fld("zl0", "renews") >= 1 && fld("zl0", "acks") >= 2; msleep(100); }
	unsigned u1 = srv_stat("req_u");
	printf("    lease 6 s: renews %ld, acks %ld, server ne unicast REQUEST dekhe %u; ip wahi: %s\n", fld("zl0", "renews"), fld("zl0", "acks"), u1 - u0,
	       has("zl0", "ip 10.9.0.100/24") ? "haan" : "nahi");
	CHECK(ok && u1 > u0 && has("zl0", "ip 10.9.0.100/24") && kernel_ip("zl0", "10.9.0.100"), "renew\n");
	return 0;
}
static int t_carrier(void)
{
	char o[160]; srv_cmd("down", o, sizeof o);
	int gone = wait_for("zl0", "state no_carrier", 3000); msleep(100);
	int no_ip = !kernel_ip("zl0", NULL) && !kernel_gw("zl0", "10.9.0.1");
	srv_cmd("up", o, sizeof o);
	int back = wait_for("zl0", "binds 2", 6000) && wait_for("zl0", "state bound", 1000);
	char hint[16] = ""; char *h = strstr(o, "hint "); (void)h;
	srv_cmd("stat", o, sizeof o);
	unsigned hv = 0; char *hp = strstr(o, "hint "); if (hp) hv = (unsigned)strtoul(hp + 5, NULL, 16);
	inet_ntop(AF_INET, &hv, hint, sizeof hint);
	printf("    zl1 down: zl0 no_carrier %s, address/route hata %s; up: dobara bound %s, DISCOVER mein pichhla IP maanga %s, time_to_ip %ld ms\n",
	       gone ? "haan" : "nahi", no_ip ? "haan" : "nahi", back ? "haan" : "nahi", hint, fld("zl0", "time_to_ip_ms"));
	CHECK(gone && no_ip && back && hv == A("10.9.0.100") && kernel_ip("zl0", "10.9.0.100") && fld("zl0", "carrier_lost") == 1, "carrier\n");
	return 0;
}
static int t_nak(void)
{
	char o[160]; srv_cmd("pool 10.9.0.150", o, sizeof o);
	char r[256]; int e = zl_net_cmd(SOCK, "RENEW zl0", r, sizeof r);
	int ok = wait_for("zl0", "ip 10.9.0.150/24", 6000);
	printf("    server ka pool badla: RENEW %s -> naks %ld, naya ip %s, purana kernel se hata %s\n", e ? "?" : "OK", fld("zl0", "naks"),
	       ok ? "10.9.0.150" : "nahi", kernel_ip("zl0", "10.9.0.100") ? "nahi" : "haan");
	CHECK(!e && ok && fld("zl0", "naks") >= 1 && kernel_ip("zl0", "10.9.0.150") && !kernel_ip("zl0", "10.9.0.100"), "nak\n");
	return 0;
}
static int as_uid(uid_t u, const char *cmd)
{
	pid_t p = fork();
	if (!p) { if (setuid(u)) _exit(99); char r[4096]; int e = zl_net_cmd(SOCK, cmd, r, sizeof r); _exit(e == 0 ? 0 : e == -EPERM ? 1 : 2); }
	int st; waitpid(p, &st, 0); return WIFEXITED(st) ? WEXITSTATUS(st) : -1;
}
static int t_control(void)
{
	int st = as_uid(5555, "STATUS"), dn = as_uid(5555, "DOWN zl0");
	char r[256]; int e1 = zl_net_cmd(SOCK, "DOWN zl0", r, sizeof r);
	int down = wait_for("zl0", "state down", 2000) && !kernel_ip("zl0", NULL);
	int e2 = zl_net_cmd(SOCK, "UP zl0", r, sizeof r);
	int up = wait_for("zl0", "state bound", 6000);
	int bad = zl_net_cmd(SOCK, "DOWN zl9", r, sizeof r);
	printf("    uid 5555: STATUS %s, DOWN %s; root DOWN: %s, UP: %s; anjaan iface: %s\n", st == 0 ? "OK" : "?", dn == 1 ? "mana" : "?",
	       down ? "link down, address hata" : "?", up ? "phir bound" : "?", bad == -ENOENT ? "no_iface" : "?");
	CHECK(st == 0 && dn == 1 && !e1 && down && !e2 && up && bad == -ENOENT, "control\n");
	return 0;
}
static int t_expiry(void)
{
	char o[160]; srv_cmd("mute", o, sizeof o);
	long ex0 = fld("zl0", "expires");
	int gone = 0; for (int i = 0; i < 120 && !gone; i++) { gone = fld("zl0", "expires") > ex0 && !kernel_ip("zl0", NULL); msleep(100); }
	long rb = fld("zl0", "rebinds");
	srv_cmd("unmute", o, sizeof o);
	int back = wait_for("zl0", "state bound", 20000);
	printf("    server chup: rebind %ld, lease khatam pe address hata %s; server wapas: bound %s\n", rb, gone ? "haan" : "nahi", back ? "haan" : "nahi");
	CHECK(gone && rb >= 1 && back, "expiry\n");
	return 0;
}
static int t_static(void)
{
	int nl = zl_nl_open(0);
	CHECK(zl_nl_veth(nl, "zl2", "zl3") == 0, "veth zl2\n");
	zl_nl_link_set_up(nl, zl_nl_ifindex("zl3"), 1);
	const char *S2 = "/tmp/zl-nt2.sock", *ST2 = "/tmp/zl-nt2.status";
	pid_t p = fork();
	if (!p) { char *av[] = { "zl-netd", "--static", "zl2=10.8.0.5/24", "--sock", (char *)S2, "--status", (char *)ST2, "--resolv", "/tmp/zl-nt2.resolv", NULL }; _exit(zl_netd_main(9, av)); }
	int ok = 0; for (int i = 0; i < 60 && !ok; i++) { ok = kernel_ip("zl2", "10.8.0.5"); msleep(50); }
	char b[1024] = ""; zl_net_cmd(S2, "STATUS", b, sizeof b);
	kill(p, SIGTERM); waitpid(p, NULL, 0);
	int gone = !kernel_ip("zl2", NULL);
	printf("    --static zl2=10.8.0.5/24: kernel mein %s, state %s; band pe hata %s\n", ok ? "haan" : "nahi", strstr(b, "state static") ? "static" : "?", gone ? "haan" : "nahi");
	CHECK(ok && strstr(b, "state static") && gone, "static\n");
	return 0;
}
static int t_term(void)
{
	int ex = stop(&netd, SIGTERM);
	printf("    SIGTERM: exit %d, address hata %s, socket hata %s\n", ex, kernel_ip("zl0", NULL) ? "nahi" : "haan", access(SOCK, F_OK) ? "haan" : "nahi");
	CHECK(ex == 0 && !kernel_ip("zl0", NULL) && access(SOCK, F_OK), "term\n");
	return 0;
}
static int t_parse(void)
{
	struct zl_dhcp_msg m = { .type = ZL_DHCP_ACK, .xid = 7, .yiaddr = A("1.2.3.4"), .server_id = A("1.2.3.1"), .lease_s = 60, .mask = A("255.255.0.0"),
	                         .router = A("1.2.3.1"), .ndns = 2, .dns = { A("8.8.8.8"), A("1.1.1.1") } };
	uint8_t b[600]; int n = zl_dhcp_build(b, sizeof b, &m); struct zl_dhcp_msg r;
	int ok = n >= 300 && !zl_dhcp_parse(b, (size_t)n, &r) && r.type == ZL_DHCP_ACK && r.yiaddr == m.yiaddr && r.lease_s == 60 && r.ndns == 2 && r.dns[1] == m.dns[1];
	b[240 + 1] = 200;                 /* pehla option ki length packet se bahar */
	int bad = zl_dhcp_parse(b, 260, &r);
	unsigned crash = 0; srand(1);
	for (int i = 0; i < 100000; i++) { uint8_t f[400]; size_t l = (size_t)(rand() % 400); for (size_t k = 0; k < l; k++) f[k] = (uint8_t)rand(); if (l > 240) { f[1] = 1; f[2] = 6; f[236] = 0x63; f[237] = 0x82; f[238] = 0x53; f[239] = 0x63; } zl_dhcp_parse(f, l, &r); crash += 0; }
	printf("    ACK bana ke padha: %s; tooti option length: %s; 100000 random packets, crash %u\n", ok ? "sahi" : "galat", bad ? "mana" : "?", crash);
	CHECK(ok && bad == -EPROTO, "parse\n");
	return 0;
}

int main(int argc, char **argv)
{
	setvbuf(stdout, NULL, _IOLBF, 0); signal(SIGPIPE, SIG_IGN);
	int require = argc > 1 && !strcmp(argv[1], "require");
	result("1 DHCP packet: banana, padhna, tooti length, fuzz", t_parse());
	if (geteuid() || unshare(CLONE_NEWNET)) { printf("SKIP 2-10: network namespace nahi (root chahiye)\n"); if (require) fails++; printf("%s: %d fail\n", fails ? "FAIL" : "PASS", fails); return fails; }
	int nl = zl_nl_open(0); zl_nl_link_set_up(nl, zl_nl_ifindex("lo"), 1);
	int e = zl_nl_veth(nl, "zl0", "zl1");
	if (e) { printf("SKIP 2-10: veth nahi bana (%s): kernel mein CONFIG_VETH chahiye\n", strerror(-e)); if (require) fails++; printf("%s: %d fail\n", fails ? "FAIL" : "PASS", fails); return fails; }
	socketpair(AF_UNIX, SOCK_SEQPACKET, 0, ctl);
	if (!(srv = fork())) { if (unshare(CLONE_NEWNET)) _exit(1); write(ctl[1], "n", 1); server(); _exit(0); }
	char c; read(ctl[0], &c, 1);
	e = zl_nl_link_netns(nl, zl_nl_ifindex("zl1"), srv);
	write(ctl[0], "g", 1); read(ctl[0], &c, 1);
	if (e) { printf("    zl1 ko namespace mein nahi bhej paaya: %s\n", strerror(-e)); fails++; }
	char *ex[] = { "--iface", "zl0" };
	netd = start_netd(2, ex);
	result("2 pehla lease: IP, gateway, DNS kernel mein", t_lease());
	result("3 raasta: gateway tak UDP", t_path());
	result("4 renew (T1): unicast REQUEST, IP wahi", t_renew());
	result("5 carrier gaya/aaya: address hata, phir wahi IP", t_carrier());
	result("6 NAK: server ne IP badla, naya liya", t_nak());
	result("7 control: STATUS sabke liye, DOWN/UP sirf root", t_control());
	result("8 server chup: rebind, lease khatam pe address hata, phir wapas", t_expiry());
	result("9 --static: seedha address, band pe hata", t_static());
	result("10 SIGTERM: address aur socket saaf", t_term());
	stop(&netd, SIGKILL); kill(srv, SIGKILL); waitpid(srv, NULL, 0);
	unlink(RES); unlink("/tmp/zl-nt2.resolv");
	printf("%s: %d fail\n", fails ? "FAIL" : "PASS", fails);
	return fails;
}
