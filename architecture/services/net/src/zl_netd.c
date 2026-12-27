/* zl_netd.c: zl-netd, chhota network manager. Har managed interface ki ek state machine:
 *
 *   DOWN (admin) -> NO_CARRIER -> DISCOVER -> REQUEST -> BOUND -> RENEW (T1, unicast) -> REBIND (T2,
 *   broadcast) -> lease khatam: address hata ke phir DISCOVER. NAK: address hata ke DISCOVER.
 *   Carrier gaya: address aur route hata (purana IP yaad, agli baar wahi maango). --static: seedha address.
 *
 * Kernel se sab rtnetlink (src/nl.c), DHCP UDP socket pe (port 68, SO_BINDTODEVICE, broadcast flag,
 * taaki address se pehle bhi jawab mile). Ek hi thread, poll loop; RT CPUs pe kabhi nahi.
 */
#define _GNU_SOURCE
#include "zl_net.h"
#include "zl_wifi.h"
#include "zl_wpa.h"
#include <linux/if_packet.h>
#include <linux/nl80211.h>
#include "../../../init/zl-init/zl_service.h"
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <net/if.h>
#include <netinet/in.h>
#include <linux/rtnetlink.h>
#include <poll.h>
#include <stdarg.h>
#include <sys/random.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

enum { ST_DOWN, ST_NO_CARRIER, ST_DISCOVER, ST_REQUEST, ST_BOUND, ST_RENEW, ST_REBIND, ST_STATIC };
static const char *st_name[] = { "down", "no_carrier", "discover", "request", "bound", "renew", "rebind", "static" };

struct iface {
	char name[16]; int ifindex; uint8_t mac[6]; int carrier, present, admin_down;
	int st, sock;
	uint32_t xid; uint64_t next_tx, retry_ms, t_start, t1, t2, expiry;
	uint32_t offer_ip, server, req_hint;          /* req_hint: pichhla IP, agli baar wahi maango */
	uint32_t ip, mask, router, dns[3]; int ndns, prefix, have_addr, have_route; uint32_t lease_s;
	uint32_t st_ip, st_gw; int st_prefix, is_static;
	unsigned discovers, offers, acks, naks, renews, rebinds, expires, carrier_lost, binds; uint64_t bound_ms;
	/* WiFi (station): want = jis network se judna hai (khali = koi nahi). Carrier tab aata hai jab
	 * kernel associate kar le; DHCP wahi purana raasta. */
	int wifi, wst; char want[33]; uint8_t bssid[6]; uint32_t freq; int32_t signal_mbm;
	struct zl_wifi_bss res[16]; int nres; uint64_t res_ms, reconnect_at;
	unsigned scans, connects, connect_fails, reconnects, disconnects;
	/* WPA2-PSK: pmk (password + SSID se, password khud nahi rakhte), EAPOL ka packet socket, handshake */
	int have_psk, pae, authorized, wpa_streak; uint8_t pmk[32]; struct zl_wpa wpa; uint64_t wpa_deadline;
	unsigned wpa_ok, wpa_fail;
};
enum { W_IDLE, W_SCANNING, W_CONNECTING, W_CONNECTED };
static const char *wst_name[] = { "idle", "scanning", "connecting", "connected" };

static struct { struct iface ifs[ZL_NET_MAX_IF]; int n, all, nl, mon, ctl; uint32_t metric;
                const char *sock, *status, *resolv; struct zl_wifi w; int have_wifi; } N;
static volatile sig_atomic_t g_stop;
static void on_sig(int s) { (void)s; g_stop = 1; }
static uint64_t now_ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (uint64_t)t.tv_sec * 1000 + (uint64_t)t.tv_nsec / 1000000; }
static int prefix_of(uint32_t mask) { return __builtin_popcount(ntohl(mask)); }
static const char *ip4(uint32_t a, char *b) { return inet_ntop(AF_INET, &a, b, 16); }

static void zlog(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void zlog(const char *fmt, ...)
{
	va_list ap; va_start(ap, fmt); fprintf(stderr, "zl-netd: "); vfprintf(stderr, fmt, ap); fputc('\n', stderr); va_end(ap);
}

static void write_resolv(void)
{
	char tmp[256]; snprintf(tmp, sizeof tmp, "%s.tmp", N.resolv);
	FILE *f = fopen(tmp, "we"); if (!f) return;
	fprintf(f, "# zl-netd ne likha\n");
	uint32_t seen[12]; int ns = 0;
	for (int i = 0; i < N.n; i++) {
		struct iface *x = &N.ifs[i];
		if (!x->have_addr) continue;
		for (int k = 0; k < x->ndns; k++) {
			int dup = 0; for (int j = 0; j < ns; j++) if (seen[j] == x->dns[k]) dup = 1;
			if (dup || ns >= 12) continue;
			seen[ns++] = x->dns[k]; char b[16]; fprintf(f, "nameserver %s\n", ip4(x->dns[k], b));
		}
	}
	fclose(f); rename(tmp, N.resolv);
}

static void drop_addr(struct iface *x, const char *why)
{
	if (x->have_route) zl_nl_default_route(N.nl, 0, x->ifindex, x->router, N.metric);
	if (x->have_addr) {
		zl_nl_addr(N.nl, 0, x->ifindex, x->ip, x->prefix);
		char b[16]; zlog("%s: %s/%d hataya (%s)", x->name, ip4(x->ip, b), x->prefix, why);
		x->req_hint = x->ip;
	}
	x->have_addr = x->have_route = 0; x->ip = 0;
	write_resolv();
}

static void apply(struct iface *x, uint32_t ip, uint32_t mask, uint32_t gw)
{
	int pfx = mask ? prefix_of(mask) : 24;
	if (x->have_addr && x->ip != ip) drop_addr(x, "naya IP");
	int e = zl_nl_addr(N.nl, 1, x->ifindex, ip, pfx);
	char b[16], g[16];
	if (e) { zlog("%s: address %s/%d: %s", x->name, ip4(ip, b), pfx, strerror(-e)); return; }
	x->ip = ip; x->mask = mask; x->prefix = pfx; x->have_addr = 1;
	if (gw) {
		e = zl_nl_default_route(N.nl, 1, x->ifindex, gw, N.metric);
		if (e) zlog("%s: default route %s: %s", x->name, ip4(gw, g), strerror(-e)); else x->have_route = 1;
	}
	x->router = gw;
	write_resolv();
}

static int open_sock(struct iface *x)
{
	if (x->sock >= 0) return 0;
	int s = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0), one = 1;
	if (s < 0) return -errno;
	setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
	setsockopt(s, SOL_SOCKET, SO_BROADCAST, &one, sizeof one);
	if (setsockopt(s, SOL_SOCKET, SO_BINDTODEVICE, x->name, (socklen_t)strlen(x->name) + 1)) { int e = -errno; close(s); return e; }
	struct sockaddr_in a = { .sin_family = AF_INET, .sin_port = htons(68) };
	if (bind(s, (struct sockaddr *)&a, sizeof a)) { int e = -errno; close(s); return e; }
	x->sock = s;
	return 0;
}

static void send_msg(struct iface *x, int type, uint32_t dst)
{
	struct zl_dhcp_msg m; memset(&m, 0, sizeof m);
	m.type = (uint8_t)type; m.xid = x->xid; memcpy(m.chaddr, x->mac, 6);
	if (type == ZL_DHCP_DISCOVER) m.req_ip = x->req_hint;
	else if (x->st == ST_REQUEST) { m.req_ip = x->offer_ip; m.server_id = x->server; }
	else m.ciaddr = x->ip;                        /* RENEW / REBIND / RELEASE: apna IP ciaddr mein */
	if (type == ZL_DHCP_RELEASE) m.server_id = x->server;
	uint8_t buf[600]; int n = zl_dhcp_build(buf, sizeof buf, &m);
	struct sockaddr_in to = { .sin_family = AF_INET, .sin_port = htons(67), .sin_addr.s_addr = dst };
	if (n > 0 && sendto(x->sock, buf, (size_t)n, 0, (struct sockaddr *)&to, sizeof to) < 0)
		zlog("%s: bhej nahi paaya: %s", x->name, strerror(errno));
}

static void set_state(struct iface *x, int st) { x->st = st; }

static void start_dhcp(struct iface *x)
{
	if (x->is_static) {
		if (!x->have_addr) apply(x, x->st_ip, x->st_prefix ? htonl(~0u << (32 - x->st_prefix)) : 0, x->st_gw);
		set_state(x, ST_STATIC); return;
	}
	int e = open_sock(x);
	if (e) { zlog("%s: DHCP socket: %s", x->name, strerror(-e)); return; }
	uint32_t r; if (getrandom(&r, sizeof r, GRND_NONBLOCK) != sizeof r) r = (uint32_t)now_ms() ^ (uint32_t)rand();
	x->xid = r; x->retry_ms = 1000; x->next_tx = now_ms(); x->t_start = now_ms();
	set_state(x, ST_DISCOVER);
}

static void tick(struct iface *x, uint64_t t)
{
	if (x->wifi && x->have_psk && !x->authorized) return;      /* WPA2: port khulne tak DHCP mat bhejo */
	if (x->st == ST_DISCOVER || x->st == ST_REQUEST) {
		if (t < x->next_tx) return;
		if (x->st == ST_REQUEST && x->retry_ms > 4000) { set_state(x, ST_DISCOVER); x->retry_ms = 1000; }   /* offer purana: phir se */
		if (x->st == ST_DISCOVER) { x->discovers++; send_msg(x, ZL_DHCP_DISCOVER, INADDR_BROADCAST); }
		else send_msg(x, ZL_DHCP_REQUEST, INADDR_BROADCAST);
		x->next_tx = t + x->retry_ms + (uint64_t)(rand() % 200);
		if (x->retry_ms < 16000) x->retry_ms *= 2;
		return;
	}
	if (x->st == ST_BOUND && t >= x->t1) { set_state(x, ST_RENEW); x->renews++; x->next_tx = t; x->xid++; }
	if ((x->st == ST_RENEW || x->st == ST_BOUND) && t >= x->t2) { set_state(x, ST_REBIND); x->rebinds++; x->next_tx = t; x->xid++; }
	if ((x->st == ST_RENEW || x->st == ST_REBIND) && t >= x->expiry) {
		x->expires++; drop_addr(x, "lease khatam"); start_dhcp(x); return;
	}
	if ((x->st == ST_RENEW || x->st == ST_REBIND) && t >= x->next_tx) {
		send_msg(x, ZL_DHCP_REQUEST, x->st == ST_RENEW ? x->server : INADDR_BROADCAST);
		uint64_t until = x->st == ST_RENEW ? x->t2 : x->expiry, half = until > t ? (until - t) / 2 : 0;
		x->next_tx = t + (half < 1000 ? 1000 : half);         /* RFC: bache waqt ka aadha, kam se kam 1 s */
	}
}

static void on_dhcp(struct iface *x)
{
	uint8_t buf[1500]; struct sockaddr_in from; socklen_t fl = sizeof from;
	ssize_t n;
	while ((n = recvfrom(x->sock, buf, sizeof buf, 0, (struct sockaddr *)&from, &fl)) > 0) {
		struct zl_dhcp_msg m;
		if (zl_dhcp_parse(buf, (size_t)n, &m) || m.op != 2 || m.xid != x->xid || memcmp(m.chaddr, x->mac, 6)) continue;
		char b[16], s[16];
		if (x->st == ST_DISCOVER && m.type == ZL_DHCP_OFFER) {
			x->offers++; x->offer_ip = m.yiaddr; x->server = m.server_id;
			set_state(x, ST_REQUEST); x->retry_ms = 1000; x->next_tx = now_ms();
			tick(x, now_ms());
		} else if ((x->st == ST_REQUEST || x->st == ST_RENEW || x->st == ST_REBIND) && m.type == ZL_DHCP_ACK) {
			int first = x->st == ST_REQUEST;
			x->acks++; x->lease_s = m.lease_s ? m.lease_s : 3600; x->server = m.server_id ? m.server_id : x->server;
			x->ndns = m.ndns; memcpy(x->dns, m.dns, sizeof x->dns);
			apply(x, m.yiaddr, m.mask, m.router);
			uint64_t t = now_ms(), L = (uint64_t)x->lease_s * 1000;
			x->t1 = t + (m.t1_s ? (uint64_t)m.t1_s * 1000 : L / 2);
			x->t2 = t + (m.t2_s ? (uint64_t)m.t2_s * 1000 : L * 7 / 8);
			x->expiry = t + L;
			if (first) { x->binds++; x->bound_ms = t - x->t_start;
			             zlog("%s: %s/%d mila (server %s, lease %u s, %llu ms mein)", x->name, ip4(m.yiaddr, b), x->prefix, ip4(x->server, s), x->lease_s,
			                  (unsigned long long)x->bound_ms); }
			set_state(x, ST_BOUND);
		} else if (m.type == ZL_DHCP_NAK && x->st != ST_DISCOVER && x->st != ST_BOUND) {
			x->naks++; zlog("%s: NAK (server %s): address chhod ke phir se", x->name, ip4(m.server_id, s));
			x->req_hint = 0; drop_addr(x, "NAK"); x->req_hint = 0; start_dhcp(x);
		}
	}
}

/* ---------------- WiFi ---------------- */
static struct iface *by_index(int idx);
static void wifi_mark(void)
{
	if (!N.have_wifi) return;
	struct zl_wifi_if wi[8]; int n = zl_wifi_ifaces(&N.w, wi, 8);
	for (int k = 0; k < n; k++) {
		struct iface *x = by_index(wi[k].ifindex);
		if (x && !x->wifi && wi[k].iftype == NL80211_IFTYPE_STATION) { x->wifi = 1; zlog("%s: WiFi (phy %u)", x->name, wi[k].wiphy); }
	}
}
static int pae_open(struct iface *x)
{
	if (x->pae >= 0) return 0;
	int s = socket(AF_PACKET, SOCK_DGRAM | SOCK_CLOEXEC | SOCK_NONBLOCK, htons(0x888E));
	if (s < 0) return -errno;
	struct sockaddr_ll a = { .sll_family = AF_PACKET, .sll_protocol = htons(0x888E), .sll_ifindex = x->ifindex };
	if (bind(s, (struct sockaddr *)&a, sizeof a)) { int e = -errno; close(s); return e; }
	x->pae = s; return 0;
}
static void pae_send(struct iface *x, const uint8_t *f, int len)
{
	struct sockaddr_ll a = { .sll_family = AF_PACKET, .sll_protocol = htons(0x888E), .sll_ifindex = x->ifindex, .sll_halen = 6 };
	memcpy(a.sll_addr, x->bssid, 6);
	if (sendto(x->pae, f, (size_t)len, 0, (struct sockaddr *)&a, sizeof a) < 0) zlog("%s: EAPOL bhej nahi paaya: %s", x->name, strerror(errno));
}
/* AP ka EAPOL-Key: msg1 pe msg2, msg3 pe msg4 + keys kernel mein + port kholo, phir DHCP */
static void on_pae(struct iface *x)
{
	uint8_t f[1024], out[256]; struct sockaddr_ll from; socklen_t fl = sizeof from; ssize_t n; int ol;
	while ((n = recvfrom(x->pae, f, sizeof f, 0, (struct sockaddr *)&from, &fl)) > 0) {
		if (!x->have_psk || x->wst != W_CONNECTED || x->authorized || memcmp(from.sll_addr, x->bssid, 6)) continue;
		int r = zl_wpa_sta_rx(&x->wpa, f, (int)n, out, &ol);
		if (r < 0) { if (r == -4) zlog("%s: msg3 ka MIC galat", x->name); continue; }
		if (ol) pae_send(x, out, ol);
		if (r != ZL_WPA_DONE) continue;
		int e1 = zl_wifi_new_key(&N.w, x->ifindex, x->bssid, 0, x->wpa.ptk + 32, 16, NULL);
		int e2 = zl_wifi_new_key(&N.w, x->ifindex, NULL, x->wpa.gtk_idx, x->wpa.gtk, x->wpa.gtk_len, x->wpa.gtk_rsc);
		int e3 = zl_wifi_authorize(&N.w, x->ifindex, x->bssid);
		memset(&x->wpa.ptk, 0, sizeof x->wpa.ptk); memset(x->wpa.gtk, 0, sizeof x->wpa.gtk);   /* keys ab kernel mein */
		if (e1 || e2 || e3) { zlog("%s: keys kernel mein nahi gaye (%d %d %d)", x->name, e1, e2, e3); zl_wifi_disconnect(&N.w, x->ifindex); continue; }
		x->authorized = 1; x->wpa_ok++; x->wpa_streak = 0; x->wpa_deadline = 0;
		zlog("%s: WPA2 handshake poora, keys kernel mein, port khula", x->name);
		x->next_tx = now_ms();                         /* DHCP abhi */
	}
}
static void wifi_connect(struct iface *x)
{
	const uint8_t *bssid = NULL; uint32_t freq = 0; int best = -100000;
	for (int i = 0; i < x->nres; i++)                 /* scan mein mila to sabse tez signal wala BSS */
		if (!strcmp(x->res[i].ssid, x->want) && x->res[i].signal_mbm > best) { best = x->res[i].signal_mbm; bssid = x->res[i].bssid; freq = x->res[i].freq; }
	x->authorized = 0;
	if (x->have_psk) { int pe = pae_open(x); if (pe) { zlog("%s: EAPOL socket: %s", x->name, strerror(-pe)); return; } }
	int e = x->have_psk ? zl_wifi_connect_rsn(&N.w, x->ifindex, x->want, bssid, freq, zl_wpa_rsn_ie, ZL_WPA_RSN_IE_LEN)
	                    : zl_wifi_connect(&N.w, x->ifindex, x->want, bssid, freq);
	if (e) { zlog("%s: \"%s\" se connect shuru nahi hua: %s", x->name, x->want, strerror(-e)); x->connect_fails++; x->reconnect_at = now_ms() + 2000; return; }
	x->wst = W_CONNECTING;
	zlog("%s: \"%s\" se jud raha%s", x->name, x->want, bssid ? "" : " (scan mein nahi dikha, kernel khud dhoondhega)");
}
static void wifi_event(void)
{
	struct zl_wifi_ev ev;
	while (zl_wifi_event(&N.w, &ev) == 1) {
		struct iface *x = by_index(ev.ifindex);
		if (!x || !x->wifi) continue;
		if (ev.cmd == NL80211_CMD_NEW_SCAN_RESULTS || ev.cmd == NL80211_CMD_SCAN_ABORTED) {
			int n = zl_wifi_results(&N.w, x->ifindex, x->res, 16);
			x->nres = n > 0 ? n : 0; x->res_ms = now_ms(); x->scans++;
			if (x->wst == W_SCANNING) x->wst = W_IDLE;
		} else if (ev.cmd == NL80211_CMD_CONNECT) {
			if (ev.status == 0) {
				x->wst = W_CONNECTED; x->connects++; memcpy(x->bssid, ev.mac, 6);
				int n = zl_wifi_results(&N.w, x->ifindex, x->res, 16); x->nres = n > 0 ? n : 0;
				for (int i = 0; i < x->nres; i++) if (!memcmp(x->res[i].bssid, ev.mac, 6)) { x->freq = x->res[i].freq; x->signal_mbm = x->res[i].signal_mbm; }
				zlog("%s: \"%s\" se juda (%02x:%02x:%02x:%02x:%02x:%02x, %u MHz)%s", x->name, x->want, ev.mac[0], ev.mac[1], ev.mac[2], ev.mac[3], ev.mac[4], ev.mac[5], x->freq,
				     x->have_psk ? ", WPA2 handshake ka intezaar" : "");
				if (x->have_psk) { zl_wpa_sta_init(&x->wpa, x->pmk, x->bssid, x->mac); x->wpa_deadline = now_ms() + 5000; }
			} else { x->wst = W_IDLE; x->connect_fails++; x->reconnect_at = now_ms() + 2000; zlog("%s: connect nahi hua (status %d)", x->name, ev.status); }
		} else if (ev.cmd == NL80211_CMD_DISCONNECT) {
			x->disconnects++; x->wst = W_IDLE; memset(x->bssid, 0, 6); x->authorized = 0; x->wpa_deadline = 0;
			zlog("%s: WiFi chhoota (reason %d%s)", x->name, ev.reason, ev.by_ap ? ", AP ne" : "");
			if (x->want[0]) x->reconnect_at = now_ms() + 1000;          /* network yaad hai: phir judo */
		}
	}
}
static void wifi_tick(struct iface *x, uint64_t t)
{
	if (x->wifi && x->wpa_deadline && t >= x->wpa_deadline && !x->authorized) {     /* handshake nahi hua */
		x->wpa_deadline = 0; x->wpa_fail++; x->wpa_streak++;
		zlog("%s: WPA2 handshake 5 s mein poora nahi hua (galat password?)%s", x->name, x->wpa_streak >= 3 ? ", 3 baar: ab nahi judunga" : "");
		zl_wifi_disconnect(&N.w, x->ifindex);
		if (x->wpa_streak >= 3) { x->want[0] = 0; x->reconnect_at = 0; return; }   /* galat password se baar baar mat judo */
		x->reconnect_at = t + 3000; return;
	}
	if (!x->wifi || !x->want[0] || x->admin_down || x->wst != W_IDLE || !x->reconnect_at || t < x->reconnect_at) return;
	x->reconnect_at = 0; x->reconnects++;
	wifi_connect(x);
}

/* carrier/flags badle */
static struct iface *by_index(int idx) { for (int i = 0; i < N.n; i++) if (N.ifs[i].present && N.ifs[i].ifindex == idx) return &N.ifs[i]; return NULL; }
static struct iface *by_name(const char *nm) { for (int i = 0; i < N.n; i++) if (!strcmp(N.ifs[i].name, nm)) return &N.ifs[i]; return NULL; }

static void link_event(void *ctx, const struct zl_nl_link *l, int deleted)
{
	(void)ctx;
	struct iface *x = by_index(l->ifindex);
	if (!x) x = by_name(l->name);
	if (!x && N.all && !deleted && l->type == 1 && N.n < ZL_NET_MAX_IF && strcmp(l->name, "lo")) {   /* naya ethernet (USB jaisa) */
		x = &N.ifs[N.n++]; memset(x, 0, sizeof *x); snprintf(x->name, sizeof x->name, "%s", l->name); x->sock = -1; x->pae = -1;
	}
	if (!x) return;
	if (deleted) {
		if (x->present) zlog("%s: interface gaya", x->name);
		x->have_addr = x->have_route = 0; x->present = 0; x->carrier = 0;
		if (x->sock >= 0) { close(x->sock); x->sock = -1; x->pae = -1; }
		set_state(x, ST_NO_CARRIER); write_resolv(); return;
	}
	if (!x->present) {
		x->present = 1; x->ifindex = l->ifindex; memcpy(x->mac, l->mac, 6);
		zlog("%s: mila (index %d)", x->name, l->ifindex);
		if (N.have_wifi) wifi_mark();
		if (!x->admin_down && !(l->flags & IFF_UP)) zl_nl_link_set_up(N.nl, x->ifindex, 1);
	}
	int was = x->carrier; x->carrier = l->carrier;
	if (x->admin_down) { set_state(x, ST_DOWN); return; }
	if (!was && x->carrier) { zlog("%s: carrier aaya", x->name); start_dhcp(x); }
	else if (was && !x->carrier) {
		zlog("%s: carrier gaya", x->name); x->carrier_lost++;
		drop_addr(x, "carrier gaya"); set_state(x, ST_NO_CARRIER);
	} else if (!x->carrier && x->st != ST_NO_CARRIER) set_state(x, ST_NO_CARRIER);
}

static int status_text(char *o, size_t cap)
{
	size_t w = 0; uint64_t t = now_ms();
	for (int i = 0; i < N.n && w < cap; i++) {
		struct iface *x = &N.ifs[i]; char ip[16] = "-", gw[16] = "-", sv[16] = "-", dn[40] = "-";
		if (x->have_addr) ip4(x->ip, ip);
		if (x->have_route) ip4(x->router, gw);
		if (x->server) ip4(x->server, sv);
		if (x->have_addr && x->ndns) { ip4(x->dns[0], dn); }
		long left = (x->st == ST_BOUND || x->st == ST_RENEW || x->st == ST_REBIND) && x->expiry > t ? (long)((x->expiry - t) / 1000) : -1;
		w += (size_t)snprintf(o + w, cap - w,
			"iface %s state %s carrier %d mac %02x:%02x:%02x:%02x:%02x:%02x ip %s/%d gw %s dns %s server %s lease_s %u left_s %ld "
			"discovers %u offers %u acks %u naks %u renews %u rebinds %u expires %u carrier_lost %u binds %u time_to_ip_ms %llu\n",
			x->name, x->present ? st_name[x->st] : "gayab", x->carrier, x->mac[0], x->mac[1], x->mac[2], x->mac[3], x->mac[4], x->mac[5],
			ip, x->have_addr ? x->prefix : 0, gw, dn, sv, x->lease_s, left, x->discovers, x->offers, x->acks, x->naks, x->renews,
			x->rebinds, x->expires, x->carrier_lost, x->binds, (unsigned long long)x->bound_ms);
		if (x->wifi && w > 0 && w < cap) {
			w--;                                          /* usi line mein jodo */
			w += (size_t)snprintf(o + w, cap - w, " wifi %s sec %s port %s wpa_ok %u wpa_fail %u ssid %s bssid %02x:%02x:%02x:%02x:%02x:%02x freq %u signal_dbm %d scans %u connects %u fails %u reconnects %u disconnects %u\n",
				wst_name[x->wst], x->have_psk ? "wpa2" : "open", x->wst != W_CONNECTED ? "-" : (!x->have_psk || x->authorized) ? "khula" : "band", x->wpa_ok, x->wpa_fail, x->want[0] ? x->want : "-", x->bssid[0], x->bssid[1], x->bssid[2], x->bssid[3], x->bssid[4], x->bssid[5],
				x->freq, x->signal_mbm / 100, x->scans, x->connects, x->connect_fails, x->reconnects, x->disconnects);
		}
	}
	return (int)w;
}

static void write_status(void)
{
	char b[4096]; status_text(b, sizeof b);
	char tmp[256]; snprintf(tmp, sizeof tmp, "%s.tmp", N.status);
	FILE *f = fopen(tmp, "we"); if (!f) return;
	fputs(b, f); fclose(f); rename(tmp, N.status);
}

static void control(int c)
{
	char m[128], r[4096]; struct pollfd pf = { c, POLLIN, 0 };
	if (poll(&pf, 1, 200) <= 0) return;
	ssize_t l = recv(c, m, sizeof m - 1, 0);
	if (l <= 0) return;
	m[l] = 0;
	char verb[16] = "", nm[16] = ""; int off = 0; sscanf(m, "%15s %15s %n", verb, nm, &off);
	const char *arg = off ? m + off : "";              /* CONNECT ke baad ka sab = SSID (space bhi chalega) */
	struct iface *x = nm[0] ? by_name(nm) : NULL;
	struct ucred cr; socklen_t cl = sizeof cr;
	int root = !getsockopt(c, SOL_SOCKET, SO_PEERCRED, &cr, &cl) && cr.uid == 0;
	int is_wifi_cmd = !strcmp(verb, "SCAN") || !strcmp(verb, "RESULTS") || !strcmp(verb, "CONNECT") || !strcmp(verb, "DISCONNECT");
	if (!strcmp(verb, "STATUS")) status_text(r, sizeof r);
	else if (strcmp(verb, "DOWN") && strcmp(verb, "UP") && strcmp(verb, "RENEW") && !is_wifi_cmd)
		snprintf(r, sizeof r, "ERR why=bad (STATUS | DOWN|UP|RENEW|SCAN|RESULTS iface | CONNECT iface SSID | DISCONNECT iface)");
	else if (!x || !x->present) snprintf(r, sizeof r, "ERR why=no_iface");
	else if (is_wifi_cmd && !x->wifi) snprintf(r, sizeof r, "ERR why=not_wifi");
	else if (!strcmp(verb, "RESULTS")) {                                    /* scan ke natije sab padh sakte */
		size_t w = (size_t)snprintf(r, sizeof r, "results %d age_ms %llu\n", x->nres, (unsigned long long)(x->res_ms ? now_ms() - x->res_ms : 0));
		for (int i = 0; i < x->nres && w < sizeof r; i++) {
			struct zl_wifi_bss *b = &x->res[i];
			w += (size_t)snprintf(r + w, sizeof r - w, "bss %02x:%02x:%02x:%02x:%02x:%02x freq %u signal_dbm %d sec %s%s ssid %s\n", b->bssid[0], b->bssid[1], b->bssid[2],
			                      b->bssid[3], b->bssid[4], b->bssid[5], b->freq, b->signal_mbm / 100, b->sec ? "wpa2" : "open", b->associated ? " (juda)" : "", b->ssid);
		}
	}
	else if (!root) snprintf(r, sizeof r, "ERR why=denied");                    /* network badalna sirf root (zl-init/settings) */
	else if (!strcmp(verb, "SCAN")) {
		int e = zl_wifi_scan(&N.w, x->ifindex);
		if (e) snprintf(r, sizeof r, "ERR why=io reason=%s", strerror(-e)); else { x->wst = x->wst == W_IDLE ? W_SCANNING : x->wst; snprintf(r, sizeof r, "OK"); }
	} else if (!strcmp(verb, "CONNECT")) {
		/* "CONNECT iface SSID" (khula) ya "CONNECT iface SSID\nPASSWORD" (WPA2) */
		char ssid[64] = "", psk[80] = ""; const char *nl = strchr(arg, '\n');
		size_t sl = nl ? (size_t)(nl - arg) : strlen(arg);
		if (sl < sizeof ssid) { memcpy(ssid, arg, sl); ssid[sl] = 0; }
		if (nl) snprintf(psk, sizeof psk, "%s", nl + 1);
		int wpa = 0; for (int i = 0; i < x->nres; i++) if (!strcmp(x->res[i].ssid, ssid) && x->res[i].sec) wpa = 1;
		size_t pl = strlen(psk);
		if (!ssid[0] || sl > 32) snprintf(r, sizeof r, "ERR why=bad reason=ssid");
		else if (wpa && !pl) snprintf(r, sizeof r, "ERR why=needs_psk");
		else if (pl && (pl < 8 || pl > 63)) snprintf(r, sizeof r, "ERR why=bad reason=psk_8_se_63_akshar");
		else {
			snprintf(x->want, sizeof x->want, "%s", ssid);
			x->have_psk = pl > 0; x->wpa_streak = 0;
			if (pl) zl_wpa_pmk(psk, ssid, x->pmk);
			if (x->wst == W_CONNECTED) zl_wifi_disconnect(&N.w, x->ifindex);
			wifi_connect(x); snprintf(r, sizeof r, "OK");
		}
		memset(psk, 0, sizeof psk); memset(m, 0, sizeof m);       /* password memory mein na rahe */
	} else if (!strcmp(verb, "DISCONNECT")) {
		x->want[0] = 0; x->reconnect_at = 0; x->have_psk = 0; memset(x->pmk, 0, sizeof x->pmk); zl_wifi_disconnect(&N.w, x->ifindex); snprintf(r, sizeof r, "OK");
	}
	else if (!strcmp(verb, "DOWN")) {
		x->admin_down = 1; drop_addr(x, "DOWN"); set_state(x, ST_DOWN); zl_nl_link_set_up(N.nl, x->ifindex, 0); snprintf(r, sizeof r, "OK");
	} else if (!strcmp(verb, "UP")) {
		x->admin_down = 0; x->carrier = 0; zl_nl_link_set_up(N.nl, x->ifindex, 1); set_state(x, ST_NO_CARRIER); snprintf(r, sizeof r, "OK");
	} else {
		if (x->st == ST_BOUND) { x->t1 = now_ms(); snprintf(r, sizeof r, "OK"); }
		else snprintf(r, sizeof r, "ERR why=not_bound state=%s", st_name[x->st]);
	}
	send(c, r, strlen(r), MSG_NOSIGNAL);
}

static int usage(void)
{
	fprintf(stderr, "zl-netd [--iface NAME]... [--static NAME=IP/PFX[,GW]] [--wifi NAME=SSID] [--sock P] [--status P] [--resolv P] [--metric N]\n"
	                "  --iface na do to saare ethernet interfaces (lo chhod ke), naye bhi (USB)\n");
	return 2;
}

int zl_netd_main(int argc, char **argv)
{
	memset(&N, 0, sizeof N);
	N.sock = ZL_NET_SOCK; N.status = ZL_NET_STATUS; N.resolv = ZL_NET_RESOLV; N.metric = 100; N.ctl = -1;
	for (int i = 1; i < argc; i++) {
		if (i + 1 >= argc) return usage();
		const char *k = argv[i], *v = argv[++i];
		if (!strcmp(k, "--iface") && N.n < ZL_NET_MAX_IF) { struct iface *x = &N.ifs[N.n++]; snprintf(x->name, sizeof x->name, "%s", v); x->sock = -1; x->pae = -1; }
		else if (!strcmp(k, "--static")) {
			char nm[16], ipb[20], gwb[20] = ""; int pfx = 24;
			if (sscanf(v, "%15[^=]=%19[^/]/%d,%19s", nm, ipb, &pfx, gwb) < 3) return usage();
			struct iface *x = by_name(nm);
			if (!x && N.n < ZL_NET_MAX_IF) { x = &N.ifs[N.n++]; snprintf(x->name, sizeof x->name, "%s", nm); x->sock = -1; x->pae = -1; }
			if (!x || inet_pton(AF_INET, ipb, &x->st_ip) != 1 || pfx < 1 || pfx > 32) return usage();
			if (gwb[0] && inet_pton(AF_INET, gwb, &x->st_gw) != 1) return usage();
			x->st_prefix = pfx; x->is_static = 1;
		}
		else if (!strcmp(k, "--wifi")) {                           /* --wifi wlan0=SSID: shuru mein judo, chhoote to phir */
			char nm[16]; const char *eq = strchr(v, '=');
			if (!eq || eq - v >= 16 || strlen(eq + 1) > 32 || !eq[1]) return usage();
			memcpy(nm, v, (size_t)(eq - v)); nm[eq - v] = 0;
			struct iface *x = by_name(nm);
			if (!x && N.n < ZL_NET_MAX_IF) { x = &N.ifs[N.n++]; snprintf(x->name, sizeof x->name, "%s", nm); x->sock = -1; x->pae = -1; }
			if (!x) return usage();
			snprintf(x->want, sizeof x->want, "%s", eq + 1);
		}
		else if (!strcmp(k, "--sock")) N.sock = v;
		else if (!strcmp(k, "--status")) N.status = v;
		else if (!strcmp(k, "--resolv")) N.resolv = v;
		else if (!strcmp(k, "--metric")) N.metric = (uint32_t)atoi(v);
		else return usage();
	}
	N.all = N.n == 0;
	signal(SIGPIPE, SIG_IGN);
	struct sigaction sa = { .sa_handler = on_sig }; sigaction(SIGTERM, &sa, NULL); sigaction(SIGINT, &sa, NULL);
	srand((unsigned)now_ms());
	if ((N.nl = zl_nl_open(0)) < 0 || (N.mon = zl_nl_open(RTMGRP_LINK)) < 0) { zlog("netlink: %s", strerror(-(N.nl < 0 ? N.nl : N.mon))); return 1; }
	fcntl(N.mon, F_SETFL, O_NONBLOCK);
	struct sockaddr_un a = { .sun_family = AF_UNIX }; snprintf(a.sun_path, sizeof a.sun_path, "%s", N.sock);
	unlink(N.sock);
	N.ctl = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
	if (N.ctl < 0 || bind(N.ctl, (struct sockaddr *)&a, sizeof a) || listen(N.ctl, 8)) { zlog("%s: %s", N.sock, strerror(errno)); return 1; }
	chmod(N.sock, 0666);                             /* STATUS sab padh sakte; badlaav sirf root (SO_PEERCRED) */
	struct zl_nl_link ls[32]; int nl = zl_nl_links(N.nl, ls, 32);
	for (int i = 0; i < nl; i++) link_event(NULL, &ls[i], 0);
	int we = zl_wifi_open(&N.w, 1);
	N.have_wifi = !we;
	if (we && we != -ENOENT) zlog("nl80211: %s (WiFi band)", strerror(-we));
	wifi_mark();
	for (int i = 0; i < N.n; i++) if (N.ifs[i].wifi && N.ifs[i].want[0]) wifi_connect(&N.ifs[i]);
	for (int i = 0; i < N.n; i++) if (!N.ifs[i].present) zlog("%s: abhi nahi hai, aane ka intezaar", N.ifs[i].name);
	write_status(); write_resolv();
	zl_service_ready();
	int wd = zl_service_watchdog_ms(); uint64_t next_status = now_ms() + 1000;
	while (!g_stop) {
		struct pollfd pf[3 + 2 * ZL_NET_MAX_IF]; int map[3 + 2 * ZL_NET_MAX_IF], np = 0;
		pf[np].fd = N.mon; pf[np].events = POLLIN; map[np++] = -1;
		pf[np].fd = N.ctl; pf[np].events = POLLIN; map[np++] = -2;
		if (N.have_wifi) { pf[np].fd = N.w.ev; pf[np].events = POLLIN; map[np++] = -3; }
		for (int i = 0; i < N.n; i++) if (N.ifs[i].sock >= 0) { pf[np].fd = N.ifs[i].sock; pf[np].events = POLLIN; map[np++] = i; }
		for (int i = 0; i < N.n; i++) if (N.ifs[i].pae >= 0) { pf[np].fd = N.ifs[i].pae; pf[np].events = POLLIN; map[np++] = 100 + i; }
		poll(pf, (nfds_t)np, 100);
		for (int k = 0; k < np; k++) {
			if (!(pf[k].revents & POLLIN)) continue;
			if (map[k] == -1) while (zl_nl_read_links(N.mon, link_event, NULL) > 0) {}
			else if (map[k] == -3) wifi_event();
			else if (map[k] == -2) { int c; while ((c = accept4(N.ctl, NULL, NULL, SOCK_CLOEXEC)) >= 0) { control(c); close(c); } }
			else if (map[k] >= 100) on_pae(&N.ifs[map[k] - 100]);
			else on_dhcp(&N.ifs[map[k]]);
		}
		uint64_t t = now_ms();
		for (int i = 0; i < N.n; i++) if (N.ifs[i].present && N.ifs[i].carrier && !N.ifs[i].admin_down) tick(&N.ifs[i], t);
		for (int i = 0; i < N.n; i++) if (N.ifs[i].present) wifi_tick(&N.ifs[i], t);
		if (wd) zl_service_alive();
		if (t >= next_status) { write_status(); next_status = t + 1000; }
	}
	for (int i = 0; i < N.n; i++) { struct iface *x = &N.ifs[i]; if (x->present) drop_addr(x, "zl-netd band"); if (x->sock >= 0) close(x->sock); if (x->pae >= 0) close(x->pae); }
	close(N.ctl); unlink(N.sock); unlink(N.status);
	if (N.have_wifi) zl_wifi_close(&N.w);
	zlog("band");
	return 0;
}
