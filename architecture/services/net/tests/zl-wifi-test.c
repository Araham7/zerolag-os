/* zl-wifi-test: zl-netd ka WiFi hissa, test kernel ke nakli radios (mac80211_hwsim) pe.
 * Radio 2 (phy1) ek bachche process ke alag network namespace mein chala jaata hai, wahan test ka
 * chhota khula AP (bina hostapd: beacon, probe, auth, assoc khud), DHCP server aur UDP echo.
 * zl-netd radio 1 (wlan0) pe: scan, connect, DHCP, AP ke nikalne pe phir judna. Root chahiye.
 * "require": nakli radios na mile to FAIL (QEMU), warna SKIP (PC).
 */
#define _GNU_SOURCE
#pragma GCC diagnostic ignored "-Wunused-result"   /* test ke pipe write/read */
#include "zl_net.h"
#include "zl_wifi.h"
#include "zl_wpa.h"
#include "test-dhcpd.h"
#include <linux/if_packet.h>
#include <errno.h>
#include <ifaddrs.h>
#include <linux/nl80211.h>
#include <net/if.h>
#include <poll.h>
#include <sched.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static const char *SOCK = "/tmp/zl-wt.sock", *ST = "/tmp/zl-wt.status", *RES = "/tmp/zl-wt.resolv", *SSID = "zl-test-ap";
static int fails, ctl[2]; static pid_t ap, netd;
#define CHECK(c, ...) do { if (!(c)) { printf("    FAIL: " __VA_ARGS__); printf("  (line %d)\n", __LINE__); return 1; } } while (0)
static void result(const char *name, int bad) { printf("%s %s\n", bad ? "FAIL" : "PASS", name); fails += bad; fflush(stdout); }
static void msleep(int ms) { struct timespec ts = { ms / 1000, (long)(ms % 1000) * 1000000L }; nanosleep(&ts, NULL); }
static uint64_t now_ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (uint64_t)t.tv_sec * 1000 + (uint64_t)t.tv_nsec / 1000000; }

/* ================= test ka khula AP (bachcha) ================= */
static uint8_t bssid[6]; static int ap_if;
static uint8_t beacon[128]; static int beacon_len, head_len;
static const uint8_t RATES[] = { 0x82, 0x84, 0x8b, 0x96, 0x0c, 0x12, 0x18, 0x24 };
static unsigned st_auth, st_assoc, st_gone, st_probe, st_wpa_ok, st_mic_fail;
static uint8_t sta[6];
/* WPA2 mode: SSID zl-test-wpa, password zerolag123, GTK index 1 */
static int wpa_mode, pae = -1; static const char *ssid_now = "zl-test-ap"; static uint8_t ap_pmk[32], gtk[16]; static struct zl_wpa hs;
static void pae_to(const uint8_t *mac, const uint8_t *f, int len)
{
	struct sockaddr_ll a = { .sll_family = AF_PACKET, .sll_protocol = htons(0x888E), .sll_ifindex = ap_if, .sll_halen = 6 };
	memcpy(a.sll_addr, mac, 6); sendto(pae, f, (size_t)len, 0, (struct sockaddr *)&a, sizeof a);
}
static int mk_mgmt(uint8_t *f, int fc, const uint8_t *da)
{
	memset(f, 0, 24); f[0] = (uint8_t)fc; memcpy(f + 4, da, 6); memcpy(f + 10, bssid, 6); memcpy(f + 16, bssid, 6);
	return 24;
}
static void build_beacon(void)
{
	static const uint8_t bc[6] = { 0xff, 0xff, 0xff, 0xff, 0xff, 0xff };
	uint8_t *f = beacon; int n = mk_mgmt(f, 0x80, bc);
	memset(f + n, 0, 8); n += 8;                       /* timestamp: kernel bharta hai */
	f[n++] = 100; f[n++] = 0;                          /* beacon interval 100 TU */
	f[n++] = wpa_mode ? 0x11 : 0x01; f[n++] = 0;       /* capability: ESS (+ privacy WPA2 mein) */
	f[n++] = 0; f[n++] = (uint8_t)strlen(ssid_now); memcpy(f + n, ssid_now, strlen(ssid_now)); n += (int)strlen(ssid_now);
	f[n++] = 1; f[n++] = sizeof RATES; memcpy(f + n, RATES, sizeof RATES); n += (int)sizeof RATES;
	f[n++] = 3; f[n++] = 1; f[n++] = 1;                /* DS: channel 1 (2412 MHz) */
	beacon_len = head_len = n;
}
static void ap_frame(struct zl_wifi *wa, const uint8_t *f, int len)
{
	if (len < 24) return;
	int fc = f[0]; const uint8_t *sa = f + 10; uint8_t r[160]; int n;
	if (fc == 0x40) {                                   /* probe request: probe response = beacon ki body */
		st_probe++;
		memcpy(r, beacon, (size_t)beacon_len); r[0] = 0x50; memcpy(r + 4, sa, 6);
		int pl = beacon_len; if (wpa_mode) { memcpy(r + pl, zl_wpa_rsn_ie, ZL_WPA_RSN_IE_LEN); pl += ZL_WPA_RSN_IE_LEN; }
		zl_wifi_send_frame(wa, ap_if, r, pl);
	} else if (fc == 0xb0 && len >= 30) {               /* auth (open): seq 2, status 0 */
		st_auth++;
		n = mk_mgmt(r, 0xb0, sa); r[n++] = 0; r[n++] = 0; r[n++] = 2; r[n++] = 0; r[n++] = 0; r[n++] = 0;
		zl_wifi_send_frame(wa, ap_if, r, n);
	} else if ((fc == 0x00 || fc == 0x20) && len >= 28) {   /* (re)assoc: station jodo, phir response */
		int ies = fc == 0x20 ? 34 : 28; uint8_t rates[16]; int nr = 0;
		for (int i = ies; i + 2 <= len; i += 2 + f[i + 1]) if (f[i] == 1 || f[i] == 50) for (int k = 0; k < f[i + 1] && nr < 16; k++) rates[nr++] = f[i + 2 + k] & 0x7f;
		if (!nr) { memcpy(rates, RATES, sizeof RATES); nr = (int)sizeof RATES; for (int k = 0; k < nr; k++) rates[k] &= 0x7f; }
		uint16_t listen = (uint16_t)(f[26] | f[27] << 8);
		zl_wifi_del_station(wa, ap_if, sa);
		int e = zl_wifi_new_station2(wa, ap_if, sa, 1, wpa_mode ? 0x0011 : 0x0001, rates, nr, listen ? listen : 10, !wpa_mode);
		n = mk_mgmt(r, fc == 0x20 ? 0x30 : 0x10, sa);
		r[n++] = wpa_mode ? 0x11 : 0x01; r[n++] = 0; r[n++] = e ? 1 : 0; r[n++] = 0; r[n++] = 1; r[n++] = 0xc0;   /* capab, status, AID 1 */
		r[n++] = 1; r[n++] = sizeof RATES; memcpy(r + n, RATES, sizeof RATES); n += (int)sizeof RATES;
		zl_wifi_send_frame(wa, ap_if, r, n);
		if (!e) {
			st_assoc++; memcpy(sta, sa, 6);
			if (wpa_mode) { uint8_t m1[256]; int l1; zl_wpa_ap_init(&hs, ap_pmk, bssid, sta, gtk, 1); zl_wpa_ap_msg1(&hs, m1, &l1); pae_to(sta, m1, l1); }
		}
	} else if (fc == 0xc0 || fc == 0xa0) { st_gone++; zl_wifi_del_station(wa, ap_if, sa); }
}
static void ap_main(void)
{
	char c; if (read(ctl[1], &c, 1) != 1) _exit(1);    /* parent phy1 ko yahan bhej de */
	struct zl_wifi wa, wf;
	if (zl_wifi_open(&wa, 0) || zl_wifi_open(&wf, 0)) _exit(2);
	struct zl_wifi_if wi[4]; int n = zl_wifi_ifaces(&wa, wi, 4);
	if (n < 1) _exit(3);
	ap_if = wi[0].ifindex; memcpy(bssid, wi[0].mac, 6);
	int nl = zl_nl_open(0); char ifn[16]; if_indextoname((unsigned)ap_if, ifn);
	zl_nl_link_set_up(nl, zl_nl_ifindex("lo"), 1);
	zl_nl_link_set_up(nl, ap_if, 0);
	if (zl_wifi_set_type(&wa, ap_if, NL80211_IFTYPE_AP)) _exit(4);
	static const uint16_t types[] = { 0x0040, 0x00b0, 0x0000, 0x0020, 0x00c0, 0x00a0 };
	for (unsigned i = 0; i < sizeof types / sizeof types[0]; i++) if (zl_wifi_register_frame(&wf, ap_if, types[i])) _exit(5);
	zl_nl_link_set_up(nl, ap_if, 1);
	build_beacon();
	int e = zl_wifi_start_ap(&wa, ap_if, beacon, head_len, (const uint8_t *)"", 0, SSID, 2412);
	if (e) { fprintf(stderr, "    AP shuru nahi hua: %s\n", strerror(-e)); _exit(6); }
	zl_nl_addr(nl, 1, ap_if, A("10.9.0.1"), 24);
	int ds = dhcpd_open(ifn), es = echo_open("10.9.0.1");
	pae = socket(AF_PACKET, SOCK_DGRAM | SOCK_NONBLOCK, htons(0x888E));
	struct sockaddr_ll la = { .sll_family = AF_PACKET, .sll_protocol = htons(0x888E), .sll_ifindex = ap_if }; bind(pae, (struct sockaddr *)&la, sizeof la);
	write(ctl[1], "r", 1);
	for (;;) {
		struct pollfd pf[5] = { { wf.fd, POLLIN, 0 }, { ds, POLLIN, 0 }, { es, POLLIN, 0 }, { ctl[1], POLLIN, 0 }, { pae, POLLIN, 0 } };
		poll(pf, 5, -1);
		if (pf[4].revents & POLLIN) {                   /* EAPOL: msg2 pe msg3, msg4 pe keys + port */
			uint8_t f[1024], o[256]; struct sockaddr_ll fr; socklen_t fl = sizeof fr; ssize_t k; int ol;
			while ((k = recvfrom(pae, f, sizeof f, 0, (struct sockaddr *)&fr, &fl)) > 0) {
				if (!wpa_mode || memcmp(fr.sll_addr, sta, 6)) continue;
				int rr = zl_wpa_ap_rx(&hs, f, (int)k, o, &ol);
				if (rr == -4) st_mic_fail++;
				if (ol) pae_to(sta, o, ol);
				if (rr == ZL_WPA_DONE && !zl_wifi_new_key(&wa, ap_if, sta, 0, hs.ptk + 32, 16, NULL) && !zl_wifi_authorize(&wa, ap_if, sta)) st_wpa_ok++;
			}
		}
		if (pf[0].revents & POLLIN) { uint8_t f[2048]; int l; while ((l = zl_wifi_recv_frame(&wf, f, sizeof f)) > 0) ap_frame(&wa, f, l); }
		if (pf[1].revents & POLLIN) dhcpd_handle(ds);
		if (pf[2].revents & POLLIN) echo_handle(es);
		if (pf[3].revents & POLLIN) {
			char m[32]; ssize_t k = read(ctl[1], m, sizeof m - 1); if (k <= 0) _exit(0); m[k] = 0;
			if (!strcmp(m, "wpa")) {                     /* AP ko WPA2 banao: naya SSID, password, group key */
				wpa_mode = 1; ssid_now = "zl-test-wpa";
				zl_wpa_pmk("zerolag123", ssid_now, ap_pmk);
				for (int i = 0; i < 16; i++) gtk[i] = (uint8_t)(0x40 + i * 3);
				zl_wifi_stop_ap(&wa, ap_if);
				build_beacon();
				int se = zl_wifi_start_ap_rsn(&wa, ap_if, beacon, head_len, zl_wpa_rsn_ie, ZL_WPA_RSN_IE_LEN, ssid_now, 2412, 1);
				int ke = zl_wifi_new_key(&wa, ap_if, NULL, 1, gtk, 16, NULL), de = zl_wifi_default_key(&wa, ap_if, 1);
				if (se || ke || de) fprintf(stderr, "    WPA2 AP: start %d key %d default %d\n", se, ke, de);
			}
			if (!strcmp(m, "kick")) {                    /* AP station ko nikaale: deauth + station hatao */
				uint8_t r[32]; int l = mk_mgmt(r, 0xc0, sta); r[l++] = 2; r[l++] = 0;   /* reason 2: auth ab valid nahi */
				zl_wifi_send_frame(&wa, ap_if, r, l); zl_wifi_del_station(&wa, ap_if, sta);
			}
			char out[200]; int l = snprintf(out, sizeof out, "probe %u auth %u assoc %u gone %u acks %u wpa_ok %u mic_fail %u", st_probe, st_auth, st_assoc, st_gone, S.acks, st_wpa_ok, st_mic_fail);
			write(ctl[1], out, (size_t)l);
		}
	}
}
static void ap_cmd(const char *c, char *o, size_t cap);
static void ap_cmd(const char *c, char *o, size_t cap) { write(ctl[0], c, strlen(c)); ssize_t n = read(ctl[0], o, cap - 1); o[n > 0 ? n : 0] = 0; }
static unsigned ap_stat(const char *k) { char o[160]; ap_cmd("stat", o, sizeof o); char *p = strstr(o, k); return p ? (unsigned)strtoul(p + strlen(k) + 1, NULL, 10) : 0; }

/* ================= zl-netd ================= */
static int stop(pid_t *p, int sig) { if (!*p) return -1; kill(*p, sig); int st; waitpid(*p, &st, 0); *p = 0; return WIFEXITED(st) ? WEXITSTATUS(st) : -1; }
static int line(char *o, size_t cap)
{
	char b[4096]; if (zl_net_cmd(SOCK, "STATUS", b, sizeof b)) return -1;
	char *p = strstr(b, "iface wlan0 "); if (!p) return -1;
	char *e = strchr(p, '\n'); size_t l = e ? (size_t)(e - p) : strlen(p); if (l >= cap) l = cap - 1; memcpy(o, p, l); o[l] = 0; return 0;
}
static int has(const char *s) { char l[1024]; return !line(l, sizeof l) && strstr(l, s); }
static long fld(const char *k) { char l[1024]; if (line(l, sizeof l)) return -1; char key[40]; snprintf(key, sizeof key, " %s ", k); char *p = strstr(l, key); return p ? atol(p + strlen(key)) : -1; }
static int wait_for(const char *s, int ms) { for (int i = 0; i < ms / 50; i++) { if (has(s)) return 1; msleep(50); } return 0; }
static int kernel_ip(const char *ifn, const char *ip)
{
	struct ifaddrs *ia, *p; int found = 0; if (getifaddrs(&ia)) return 0;
	for (p = ia; p; p = p->ifa_next) {
		if (!p->ifa_addr || p->ifa_addr->sa_family != AF_INET || strcmp(p->ifa_name, ifn)) continue;
		char b[16]; inet_ntop(AF_INET, &((struct sockaddr_in *)p->ifa_addr)->sin_addr, b, sizeof b);
		if (!ip || !strcmp(b, ip)) found = 1;
	}
	freeifaddrs(ia); return found;
}

static int t_found(void)
{
	int ok = wait_for(" wifi idle", 3000);
	char l[1024] = ""; line(l, sizeof l);
	printf("    %s\n", l);
	CHECK(ok && has("carrier 0"), "wlan0 WiFi nahi dikha\n");
	return 0;
}
static int t_scan(void)
{
	char r[4096]; uint64_t t0 = now_ms();
	CHECK(zl_net_cmd(SOCK, "SCAN wlan0", r, sizeof r) == 0, "SCAN: %s\n", r);
	int ok = 0;
	for (int i = 0; i < 100 && !ok; i++) { msleep(100); zl_net_cmd(SOCK, "RESULTS wlan0", r, sizeof r); ok = strstr(r, "ssid zl-test-ap") != NULL && fld("scans") >= 1; }
	char *b = strstr(r, "bss "); char one[200] = ""; if (b) { char *e = strchr(b, '\n'); size_t l = e ? (size_t)(e - b) : strlen(b); if (l > 199) l = 199; memcpy(one, b, l); }
	printf("    scan %llu ms mein khatam; %s\n", (unsigned long long)(now_ms() - t0), one);
	CHECK(ok && strstr(r, "freq 2412") && strstr(r, "sec open"), "scan mein AP nahi\n");
	return 0;
}
static int t_connect(void)
{
	char r[256]; uint64_t t0 = now_ms();
	CHECK(zl_net_cmd(SOCK, "CONNECT wlan0 zl-test-ap", r, sizeof r) == 0, "CONNECT: %s\n", r);
	int c = wait_for(" wifi connected", 5000); uint64_t t1 = now_ms();
	int b = wait_for("state bound", 8000); uint64_t t2 = now_ms();
	char l[1024] = ""; line(l, sizeof l);
	printf("    %s\n    juda %llu ms mein, IP %llu ms mein; kernel ip %s; AP: auth %u assoc %u\n", l, (unsigned long long)(t1 - t0), (unsigned long long)(t2 - t0),
	       kernel_ip("wlan0", "10.9.0.100") ? "10.9.0.100" : "nahi", ap_stat("auth"), ap_stat("assoc"));
	CHECK(c && b && has("ip 10.9.0.100/24") && kernel_ip("wlan0", "10.9.0.100") && ap_stat("assoc") >= 1, "connect\n");
	return 0;
}
static int t_path(void)
{
	int s = socket(AF_INET, SOCK_DGRAM, 0); struct sockaddr_in to = { .sin_family = AF_INET, .sin_port = htons(7), .sin_addr.s_addr = A("10.9.0.1") };
	struct timeval tv = { 1, 0 }; setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
	int got = 0; uint64_t t0 = now_ms();
	for (int i = 0; i < 20; i++) { char b[16]; sendto(s, "zl", 2, 0, (struct sockaddr *)&to, sizeof to); if (recv(s, b, sizeof b, 0) == 2) got++; }
	close(s);
	printf("    hawa ke raaste (nakli radio) AP tak UDP echo: 20 mein %d, %.1f ms har ek\n", got, got ? (double)(now_ms() - t0) / got : 0.0);
	CHECK(got == 20, "raasta\n");
	return 0;
}
static int t_kick(void)
{
	char o[160]; ap_cmd("kick", o, sizeof o);
	int lost = 0; for (int i = 0; i < 60 && !lost; i++) { lost = fld("disconnects") >= 1; msleep(50); }
	int back = wait_for(" wifi connected", 8000) && wait_for("state bound", 8000);
	int dropped = fld("carrier_lost") >= 1;           /* chhootte hi carrier gaya = address hata (zl-netd ka niyam) */
	printf("    AP ne nikala: disconnect %s, carrier gaya aur address hata %s; khud phir juda %s (reconnects %ld), IP %s\n", lost ? "dikha" : "nahi", dropped ? "haan" : "nahi",
	       back ? "haan" : "nahi", fld("reconnects"), kernel_ip("wlan0", "10.9.0.100") ? "wapas" : "nahi");
	CHECK(lost && dropped && back && fld("reconnects") >= 1 && kernel_ip("wlan0", "10.9.0.100"), "kick\n");
	return 0;
}
static int as_uid(uid_t u, const char *cmd)
{
	pid_t p = fork();
	if (!p) { if (setuid(u)) _exit(99); char r[4096]; int e = zl_net_cmd(SOCK, cmd, r, sizeof r); _exit(e == 0 ? 0 : e == -EPERM ? 1 : 2); }
	int st; waitpid(p, &st, 0); return WIFEXITED(st) ? WEXITSTATUS(st) : -1;
}
static int t_perm(void)
{
	int res = as_uid(5555, "RESULTS wlan0"), sc = as_uid(5555, "SCAN wlan0"), co = as_uid(5555, "CONNECT wlan0 x");
	char r[256]; int nw = zl_net_cmd(SOCK, "SCAN lo", r, sizeof r);
	printf("    uid 5555: RESULTS %s, SCAN %s, CONNECT %s; lo pe SCAN: %s\n", res == 0 ? "OK" : "?", sc == 1 ? "mana" : "?", co == 1 ? "mana" : "?", strstr(r, "not_wifi") || strstr(r, "no_iface") ? "mana" : r);
	CHECK(res == 0 && sc == 1 && co == 1 && nw, "perm\n");
	return 0;
}
static int t_disconnect(void)
{
	char r[256]; CHECK(zl_net_cmd(SOCK, "DISCONNECT wlan0", r, sizeof r) == 0, "DISCONNECT\n");
	int idle = wait_for(" wifi idle", 3000); msleep(2500);
	int stays = has(" wifi idle") && !kernel_ip("wlan0", NULL);
	printf("    DISCONNECT: wifi idle %s, 2.5 s baad bhi nahi juda aur address nahi %s\n", idle ? "haan" : "nahi", stays ? "haan" : "nahi");
	CHECK(idle && stays && has("ssid -"), "disconnect\n");
	return 0;
}
static int t_wpa_needs(void)
{
	char o[200], r[4096]; ap_cmd("wpa", o, sizeof o);
	CHECK(zl_net_cmd(SOCK, "SCAN wlan0", r, sizeof r) == 0, "SCAN\n");
	int ok = 0;
	for (int i = 0; i < 100 && !ok; i++) { msleep(100); zl_net_cmd(SOCK, "RESULTS wlan0", r, sizeof r); ok = strstr(r, "sec wpa2 ssid zl-test-wpa") != NULL; }
	int e = zl_net_cmd(SOCK, "CONNECT wlan0 zl-test-wpa", r, sizeof r);
	char r2[256]; int e2 = zl_net_cmd(SOCK, "CONNECT wlan0 zl-test-wpa\nchhota", r2, sizeof r2);
	printf("    AP ab WPA2: scan mein \"sec wpa2\" %s; bina password CONNECT: %s; 6 akshar ka password: %s\n", ok ? "haan" : "nahi", e ? r : "?", e2 ? r2 : "?");
	CHECK(ok && e && strstr(r, "needs_psk") && e2 && strstr(r2, "psk"), "wpa needs\n");
	return 0;
}
static int t_wpa_wrong(void)
{
	char r[256]; unsigned mf0 = ap_stat("mic_fail");
	CHECK(zl_net_cmd(SOCK, "CONNECT wlan0 zl-test-wpa\ngalat-password", r, sizeof r) == 0, "CONNECT: %s\n", r);
	int failed = 0; for (int i = 0; i < 160 && !failed; i++) { failed = fld("wpa_fail") >= 1; msleep(50); }
	unsigned mf = ap_stat("mic_fail") - mf0;
	printf("    galat password: AP ko MIC nahi mila %u baar, zl-netd wpa_fail %ld, IP %s, AP ne port nahi khola (wpa_ok %u)\n", mf, fld("wpa_fail"),
	       kernel_ip("wlan0", NULL) ? "MILA (galat)" : "nahi", ap_stat("wpa_ok"));
	CHECK(failed && mf >= 1 && !kernel_ip("wlan0", NULL) && ap_stat("wpa_ok") == 0, "galat password\n");
	return 0;
}
static int t_wpa_ok(void)
{
	char r[256]; uint64_t t0 = now_ms();
	CHECK(zl_net_cmd(SOCK, "CONNECT wlan0 zl-test-wpa\nzerolag123", r, sizeof r) == 0, "CONNECT: %s\n", r);
	int ok = wait_for("port khula", 15000); uint64_t t1 = now_ms();
	int b = ok && wait_for("state bound", 10000); uint64_t t2 = now_ms();
	char l[1200] = ""; line(l, sizeof l); char *w = strstr(l, " wifi ");
	printf("    sahi password: handshake + port %llu ms, IP %llu ms (PBKDF2 4096 iterations shamil); AP wpa_ok %u\n   %s\n",
	       (unsigned long long)(t1 - t0), (unsigned long long)(t2 - t0), ap_stat("wpa_ok"), w ? w : l);
	CHECK(ok && b && ap_stat("wpa_ok") >= 1 && kernel_ip("wlan0", "10.9.0.100"), "wpa ok\n");
	return 0;
}
static int t_wpa_path(void)
{
	/* CCMP keys dono taraf sahi hon tabhi frames decrypt hote: echo chale = keys mile */
	int s = socket(AF_INET, SOCK_DGRAM, 0); struct sockaddr_in to = { .sin_family = AF_INET, .sin_port = htons(7), .sin_addr.s_addr = A("10.9.0.1") };
	struct timeval tv = { 1, 0 }; setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
	int got = 0; for (int i = 0; i < 20; i++) { char b[16]; sendto(s, "zl", 2, 0, (struct sockaddr *)&to, sizeof to); if (recv(s, b, sizeof b, 0) == 2) got++; }
	close(s);
	printf("    encrypted (CCMP) raaste AP tak UDP echo: 20 mein %d\n", got);
	CHECK(got == 20, "wpa path\n");
	return 0;
}
static int t_term(void)
{
	int ex = stop(&netd, SIGTERM);
	printf("    SIGTERM: exit %d, socket hata %s\n", ex, access(SOCK, F_OK) ? "haan" : "nahi");
	CHECK(ex == 0 && access(SOCK, F_OK), "term\n");
	return 0;
}

int main(int argc, char **argv)
{
	setvbuf(stdout, NULL, _IOLBF, 0); signal(SIGPIPE, SIG_IGN);
	int require = argc > 1 && !strcmp(argv[1], "require");
	struct zl_wifi w; struct zl_wifi_if wi[8]; int n = -1;
	if (!geteuid() && !zl_wifi_open(&w, 0)) n = zl_wifi_ifaces(&w, wi, 8);
	int i0 = -1, i1 = -1;
	for (int i = 0; i < n; i++) { if (!strcmp(wi[i].name, "wlan0")) i0 = i; if (!strcmp(wi[i].name, "wlan1")) i1 = i; }
	if (i0 < 0 || i1 < 0) {
		printf("SKIP 1-12: nakli WiFi radios (wlan0, wlan1) nahi: test kernel (CONFIG_MAC80211_HWSIM) aur root chahiye\n");
		if (require) fails++;
		printf("%s: %d fail\n", fails ? "FAIL" : "PASS", fails); return fails;
	}
	socketpair(AF_UNIX, SOCK_SEQPACKET, 0, ctl);
	if (!(ap = fork())) { if (unshare(CLONE_NEWNET)) _exit(1); write(ctl[1], "n", 1); ap_main(); _exit(0); }
	char c; read(ctl[0], &c, 1);
	int e = zl_wifi_wiphy_netns(&w, wi[i1].wiphy, ap);
	write(ctl[0], "g", 1);
	struct pollfd pf = { ctl[0], POLLIN, 0 };
	if (e || poll(&pf, 1, 5000) <= 0 || read(ctl[0], &c, 1) != 1) {
		int st = 0; waitpid(ap, &st, WNOHANG);
		printf("    test AP shuru nahi hua (netns %s, bachcha exit %d)\n", e ? strerror(-e) : "OK", WIFEXITED(st) ? WEXITSTATUS(st) : -1);
		fails++; printf("FAIL: %d fail\n", fails); return fails;
	}
	printf("    test AP \"%s\" chalu: phy%u alag namespace mein, 2412 MHz, khula\n", SSID, wi[i1].wiphy);
	unlink(ST);
	if (!(netd = fork())) { char *av[] = { "zl-netd", "--iface", "wlan0", "--sock", (char *)SOCK, "--status", (char *)ST, "--resolv", (char *)RES, NULL }; _exit(zl_netd_main(9, av)); }
	for (int i = 0; i < 300 && access(ST, F_OK); i++) msleep(10);
	result("1 wlan0 WiFi pehchana, carrier 0", t_found());
	result("2 scan: test AP dikha (khula, 2412 MHz)", t_scan());
	result("3 connect: juda, DHCP se IP", t_connect());
	result("4 raasta: hawa se AP tak UDP", t_path());
	result("5 AP ne nikala: address hata, khud phir juda", t_kick());
	result("6 ijazat: RESULTS sab, SCAN/CONNECT sirf root", t_perm());
	result("7 DISCONNECT: chhoda, phir nahi juda", t_disconnect());
	result("8 WPA2 AP: scan mein wpa2, bina password mana", t_wpa_needs());
	result("9 galat password: handshake fail, IP nahi", t_wpa_wrong());
	result("10 sahi password: 4-way handshake, keys, port, IP", t_wpa_ok());
	result("11 encrypted raasta: AP tak UDP", t_wpa_path());
	result("12 SIGTERM", t_term());
	stop(&netd, SIGKILL); kill(ap, SIGKILL); waitpid(ap, NULL, 0); unlink(RES);
	printf("%s: %d fail\n", fails ? "FAIL" : "PASS", fails);
	return fails;
}
