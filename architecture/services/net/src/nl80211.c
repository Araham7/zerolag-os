/* nl80211.c: WiFi, kernel ke nl80211 (generic netlink) se seedha, bina libnl.
 * Client: interfaces, scan (trigger + results), connect/disconnect (kernel ka SME, open network),
 * events (scan khatam, connect, disconnect). Test AP ke liye bhi chhote helpers (START_AP, frames,
 * station) taaki nakli radio (mac80211_hwsim) pe bina hostapd ke khula AP chal sake.
 */
#define _GNU_SOURCE
#include "zl_net.h"
#include "zl_wifi.h"
#include <errno.h>
#include <linux/genetlink.h>
#include <linux/netlink.h>
#include <linux/nl80211.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

static uint32_t g_seq = 100;

struct msg { struct nlmsghdr h; struct genlmsghdr g; char a[1600]; };
static void m_init(struct msg *m, int family, int cmd, int flags)
{
	memset(m, 0, sizeof m->h + sizeof m->g + 64);
	m->h.nlmsg_len = NLMSG_LENGTH(GENL_HDRLEN); m->h.nlmsg_type = (uint16_t)family;
	m->h.nlmsg_flags = (uint16_t)(NLM_F_REQUEST | flags); m->g.cmd = (uint8_t)cmd; m->g.version = 1;
}
static struct nlattr *put(struct msg *m, int type, const void *d, size_t l)
{
	struct nlattr *a = (struct nlattr *)((char *)&m->h + NLMSG_ALIGN(m->h.nlmsg_len));
	a->nla_type = (uint16_t)type; a->nla_len = (uint16_t)(NLA_HDRLEN + l);
	if (l) memcpy((char *)a + NLA_HDRLEN, d, l);
	m->h.nlmsg_len = NLMSG_ALIGN(m->h.nlmsg_len) + NLA_ALIGN(a->nla_len);
	return a;
}
static void put32(struct msg *m, int t, uint32_t v) { put(m, t, &v, 4); }
static void put16(struct msg *m, int t, uint16_t v) { put(m, t, &v, 2); }
static void putflag(struct msg *m, int t) { put(m, t, NULL, 0); }
static void nest_end(struct msg *m, struct nlattr *a) { a->nla_len = (uint16_t)((char *)&m->h + m->h.nlmsg_len - (char *)a); }
#define FOR_ATTR(a, start, len) for (struct nlattr *a = (struct nlattr *)(start); (char *)a + NLA_HDRLEN <= (char *)(start) + (len) && a->nla_len >= NLA_HDRLEN && (char *)a + a->nla_len <= (char *)(start) + (len); a = (struct nlattr *)((char *)a + NLA_ALIGN(a->nla_len)))
#define ADATA(a) ((void *)((char *)(a) + NLA_HDRLEN))
#define ALEN(a) ((int)(a)->nla_len - NLA_HDRLEN)
#define ATYPE(a) ((a)->nla_type & NLA_TYPE_MASK)

static int gsock(void)
{
	int fd = socket(AF_NETLINK, SOCK_RAW | SOCK_CLOEXEC, NETLINK_GENERIC);
	if (fd < 0) return -errno;
	struct sockaddr_nl sa = { .nl_family = AF_NETLINK };
	if (bind(fd, (struct sockaddr *)&sa, sizeof sa)) { int e = -errno; close(fd); return e; }
	int one = 1; setsockopt(fd, SOL_NETLINK, NETLINK_EXT_ACK, &one, sizeof one);
	return fd;
}

/* bhejo; dump/reply har message cb ko; ACK/DONE pe 0, error pe -errno */
static int xfer(int fd, struct msg *m, int (*cb)(void *ctx, struct genlmsghdr *g, int len), void *ctx)
{
	m->h.nlmsg_seq = g_seq++; m->h.nlmsg_flags |= NLM_F_ACK;
	if (send(fd, m, m->h.nlmsg_len, 0) < 0) return -errno;
	static char buf[65536];
	for (;;) {
		ssize_t n = recv(fd, buf, sizeof buf, 0);
		if (n < 0) { if (errno == EINTR) continue; return -errno; }
		for (struct nlmsghdr *r = (void *)buf; NLMSG_OK(r, (unsigned)n); r = NLMSG_NEXT(r, n)) {
			if (r->nlmsg_seq != m->h.nlmsg_seq) continue;
			if (r->nlmsg_type == NLMSG_ERROR) return ((struct nlmsgerr *)NLMSG_DATA(r))->error;
			if (r->nlmsg_type == NLMSG_DONE) return 0;
			if (cb) cb(ctx, NLMSG_DATA(r), (int)(r->nlmsg_len - NLMSG_LENGTH(GENL_HDRLEN)));
		}
	}
}

struct fam { const char *name; int id; uint32_t grp_scan, grp_mlme; };
static int fam_cb(void *ctx, struct genlmsghdr *g, int len)
{
	struct fam *f = ctx;
	FOR_ATTR(a, (char *)g + GENL_HDRLEN, len) {
		if (ATYPE(a) == CTRL_ATTR_FAMILY_ID) f->id = *(uint16_t *)ADATA(a);
		if (ATYPE(a) == CTRL_ATTR_MCAST_GROUPS) {
			FOR_ATTR(gr, ADATA(a), ALEN(a)) {
				const char *nm = NULL; uint32_t id = 0;
				FOR_ATTR(x, ADATA(gr), ALEN(gr)) {
					if (ATYPE(x) == CTRL_ATTR_MCAST_GRP_NAME) nm = ADATA(x);
					if (ATYPE(x) == CTRL_ATTR_MCAST_GRP_ID) id = *(uint32_t *)ADATA(x);
				}
				if (nm && !strcmp(nm, "scan")) f->grp_scan = id;
				if (nm && !strcmp(nm, "mlme")) f->grp_mlme = id;
			}
		}
	}
	return 0;
}

int zl_wifi_open(struct zl_wifi *w, int events)
{
	memset(w, 0, sizeof *w); w->fd = w->ev = -1;
	if ((w->fd = gsock()) < 0) return w->fd;
	struct fam f = { "nl80211", -1, 0, 0 };
	struct msg m; m_init(&m, GENL_ID_CTRL, CTRL_CMD_GETFAMILY, 0);
	put(&m, CTRL_ATTR_FAMILY_NAME, "nl80211", 8);
	int e = xfer(w->fd, &m, fam_cb, &f);
	if (e || f.id < 0) { close(w->fd); w->fd = -1; return e ? e : -ENOENT; }   /* kernel mein WiFi (cfg80211) nahi */
	w->family = f.id;
	if (events) {
		if ((w->ev = gsock()) < 0) return w->ev;
		setsockopt(w->ev, SOL_NETLINK, NETLINK_ADD_MEMBERSHIP, &f.grp_scan, sizeof f.grp_scan);
		setsockopt(w->ev, SOL_NETLINK, NETLINK_ADD_MEMBERSHIP, &f.grp_mlme, sizeof f.grp_mlme);
	}
	return 0;
}
void zl_wifi_close(struct zl_wifi *w) { if (w->fd >= 0) close(w->fd); if (w->ev >= 0) close(w->ev); w->fd = w->ev = -1; }

struct ifl { struct zl_wifi_if *out; int max, n; };
static int if_cb(void *ctx, struct genlmsghdr *g, int len)
{
	struct ifl *l = ctx; if (l->n >= l->max) return 0;
	struct zl_wifi_if *x = &l->out[l->n]; memset(x, 0, sizeof *x); x->ifindex = -1;
	FOR_ATTR(a, (char *)g + GENL_HDRLEN, len) {
		switch (ATYPE(a)) {
		case NL80211_ATTR_IFINDEX: x->ifindex = *(int *)ADATA(a); break;
		case NL80211_ATTR_IFNAME: snprintf(x->name, sizeof x->name, "%s", (char *)ADATA(a)); break;
		case NL80211_ATTR_WIPHY: x->wiphy = *(uint32_t *)ADATA(a); break;
		case NL80211_ATTR_IFTYPE: x->iftype = *(uint32_t *)ADATA(a); break;
		case NL80211_ATTR_MAC: if (ALEN(a) == 6) memcpy(x->mac, ADATA(a), 6); break;
		case NL80211_ATTR_WIPHY_FREQ: x->freq = *(uint32_t *)ADATA(a); break;
		}
	}
	if (x->ifindex >= 0) l->n++;
	return 0;
}
int zl_wifi_ifaces(struct zl_wifi *w, struct zl_wifi_if *out, int max)
{
	struct ifl l = { out, max, 0 };
	struct msg m; m_init(&m, w->family, NL80211_CMD_GET_INTERFACE, NLM_F_DUMP);
	int e = xfer(w->fd, &m, if_cb, &l);
	return e ? e : l.n;
}

int zl_wifi_scan(struct zl_wifi *w, int ifindex)
{
	struct msg m; m_init(&m, w->family, NL80211_CMD_TRIGGER_SCAN, 0);
	put32(&m, NL80211_ATTR_IFINDEX, (uint32_t)ifindex);
	struct nlattr *s = put(&m, NL80211_ATTR_SCAN_SSIDS, NULL, 0);
	put(&m, 1, NULL, 0);                         /* wildcard SSID: active scan */
	nest_end(&m, s);
	return xfer(w->fd, &m, NULL, NULL);
}

static void parse_ies(const uint8_t *ie, int len, struct zl_wifi_bss *b)
{
	for (int i = 0; i + 2 <= len; ) {
		int id = ie[i], l = ie[i + 1];
		if (i + 2 + l > len) break;
		if (id == 0 && l <= 32) { memcpy(b->ssid, ie + i + 2, (size_t)l); b->ssid[l] = 0; b->ssid_len = l; }
		if (id == 48) b->sec = ZL_WIFI_WPA2;           /* RSN IE */
		i += 2 + l;
	}
}
struct bl { struct zl_wifi_bss *out; int max, n; };
static int bss_cb(void *ctx, struct genlmsghdr *g, int len)
{
	struct bl *l = ctx; if (l->n >= l->max) return 0;
	FOR_ATTR(a, (char *)g + GENL_HDRLEN, len) {
		if (ATYPE(a) != NL80211_ATTR_BSS) continue;
		struct zl_wifi_bss *b = &l->out[l->n]; memset(b, 0, sizeof *b);
		FOR_ATTR(x, ADATA(a), ALEN(a)) {
			switch (ATYPE(x)) {
			case NL80211_BSS_BSSID: if (ALEN(x) == 6) memcpy(b->bssid, ADATA(x), 6); break;
			case NL80211_BSS_FREQUENCY: b->freq = *(uint32_t *)ADATA(x); break;
			case NL80211_BSS_SIGNAL_MBM: b->signal_mbm = *(int32_t *)ADATA(x); break;
			case NL80211_BSS_INFORMATION_ELEMENTS: parse_ies(ADATA(x), ALEN(x), b); break;
			case NL80211_BSS_STATUS: b->associated = *(uint32_t *)ADATA(x) == NL80211_BSS_STATUS_ASSOCIATED; break;
			}
		}
		l->n++;
	}
	return 0;
}
int zl_wifi_results(struct zl_wifi *w, int ifindex, struct zl_wifi_bss *out, int max)
{
	struct bl l = { out, max, 0 };
	struct msg m; m_init(&m, w->family, NL80211_CMD_GET_SCAN, NLM_F_DUMP);
	put32(&m, NL80211_ATTR_IFINDEX, (uint32_t)ifindex);
	int e = xfer(w->fd, &m, bss_cb, &l);
	return e ? e : l.n;
}

#define SUITE_CCMP 0x000FAC04
#define SUITE_PSK  0x000FAC02
/* WPA2 ke attrs (CONNECT aur START_AP dono mein): kernel ko batao ki data port 4-way handshake tak band */
static void put_rsn(struct msg *m, const uint8_t *rsn_ie, int rsn_len, int with_ie)
{
	putflag(m, NL80211_ATTR_PRIVACY);
	put32(m, NL80211_ATTR_WPA_VERSIONS, NL80211_WPA_VERSION_2);
	put32(m, NL80211_ATTR_CIPHER_SUITES_PAIRWISE, SUITE_CCMP);
	put32(m, NL80211_ATTR_CIPHER_SUITE_GROUP, SUITE_CCMP);
	put32(m, NL80211_ATTR_AKM_SUITES, SUITE_PSK);
	putflag(m, NL80211_ATTR_CONTROL_PORT);
	if (with_ie) put(m, NL80211_ATTR_IE, rsn_ie, (size_t)rsn_len);
}
int zl_wifi_connect(struct zl_wifi *w, int ifindex, const char *ssid, const uint8_t *bssid, uint32_t freq)
{
	return zl_wifi_connect_rsn(w, ifindex, ssid, bssid, freq, NULL, 0);
}
int zl_wifi_connect_rsn(struct zl_wifi *w, int ifindex, const char *ssid, const uint8_t *bssid, uint32_t freq, const uint8_t *rsn_ie, int rsn_len)
{
	struct msg m; m_init(&m, w->family, NL80211_CMD_CONNECT, 0);
	put32(&m, NL80211_ATTR_IFINDEX, (uint32_t)ifindex);
	put(&m, NL80211_ATTR_SSID, ssid, strlen(ssid));
	if (bssid) put(&m, NL80211_ATTR_MAC, bssid, 6);
	if (freq) put32(&m, NL80211_ATTR_WIPHY_FREQ, freq);
	put32(&m, NL80211_ATTR_AUTH_TYPE, NL80211_AUTHTYPE_OPEN_SYSTEM);
	if (rsn_ie) put_rsn(&m, rsn_ie, rsn_len, 1);
	return xfer(w->fd, &m, NULL, NULL);
}
/* key kernel mein: mac = pairwise (us station ka), NULL = group. seq = group ka RSC (6 bytes) */
int zl_wifi_new_key(struct zl_wifi *w, int ifindex, const uint8_t *mac, int idx, const uint8_t *key, int klen, const uint8_t *seq)
{
	struct msg m; m_init(&m, w->family, NL80211_CMD_NEW_KEY, 0);
	put32(&m, NL80211_ATTR_IFINDEX, (uint32_t)ifindex);
	if (mac) put(&m, NL80211_ATTR_MAC, mac, 6);
	struct nlattr *k = put(&m, NL80211_ATTR_KEY, NULL, 0);
	put(&m, NL80211_KEY_DATA, key, (size_t)klen);
	uint8_t i8 = (uint8_t)idx; put(&m, NL80211_KEY_IDX, &i8, 1);
	put32(&m, NL80211_KEY_CIPHER, SUITE_CCMP);
	if (seq) put(&m, NL80211_KEY_SEQ, seq, 6);
	put32(&m, NL80211_KEY_TYPE, mac ? NL80211_KEYTYPE_PAIRWISE : NL80211_KEYTYPE_GROUP);
	nest_end(&m, k);
	return xfer(w->fd, &m, NULL, NULL);
}
/* AP: group key se bhejna (broadcast/multicast) */
int zl_wifi_default_key(struct zl_wifi *w, int ifindex, int idx)
{
	struct msg m; m_init(&m, w->family, NL80211_CMD_SET_KEY, 0);
	put32(&m, NL80211_ATTR_IFINDEX, (uint32_t)ifindex);
	struct nlattr *k = put(&m, NL80211_ATTR_KEY, NULL, 0);
	uint8_t i8 = (uint8_t)idx; put(&m, NL80211_KEY_IDX, &i8, 1);
	putflag(&m, NL80211_KEY_DEFAULT);
	struct nlattr *t = put(&m, NL80211_KEY_DEFAULT_TYPES, NULL, 0);
	putflag(&m, NL80211_KEY_DEFAULT_TYPE_MULTICAST); nest_end(&m, t);
	nest_end(&m, k);
	return xfer(w->fd, &m, NULL, NULL);
}
/* handshake ke baad data port kholo (phone pe mac = AP, AP pe mac = station) */
int zl_wifi_authorize(struct zl_wifi *w, int ifindex, const uint8_t *mac)
{
	struct msg m; m_init(&m, w->family, NL80211_CMD_SET_STATION, 0);
	put32(&m, NL80211_ATTR_IFINDEX, (uint32_t)ifindex); put(&m, NL80211_ATTR_MAC, mac, 6);
	struct nl80211_sta_flag_update fu = { .mask = 1u << NL80211_STA_FLAG_AUTHORIZED, .set = 1u << NL80211_STA_FLAG_AUTHORIZED };
	put(&m, NL80211_ATTR_STA_FLAGS2, &fu, sizeof fu);
	return xfer(w->fd, &m, NULL, NULL);
}
int zl_wifi_stop_ap(struct zl_wifi *w, int ifindex)
{
	struct msg m; m_init(&m, w->family, NL80211_CMD_STOP_AP, 0);
	put32(&m, NL80211_ATTR_IFINDEX, (uint32_t)ifindex);
	return xfer(w->fd, &m, NULL, NULL);
}
int zl_wifi_disconnect(struct zl_wifi *w, int ifindex)
{
	struct msg m; m_init(&m, w->family, NL80211_CMD_DISCONNECT, 0);
	put32(&m, NL80211_ATTR_IFINDEX, (uint32_t)ifindex);
	put16(&m, NL80211_ATTR_REASON_CODE, 3);       /* station chhod raha */
	return xfer(w->fd, &m, NULL, NULL);
}

int zl_wifi_event(struct zl_wifi *w, struct zl_wifi_ev *ev)
{
	static char buf[65536];
	ssize_t n = recv(w->ev, buf, sizeof buf, MSG_DONTWAIT);
	if (n < 0) return errno == EAGAIN ? 0 : -errno;
	memset(ev, 0, sizeof *ev);
	struct nlmsghdr *r = (void *)buf;
	if (!NLMSG_OK(r, (unsigned)n) || r->nlmsg_type != w->family) return 0;
	struct genlmsghdr *g = NLMSG_DATA(r);
	ev->cmd = g->cmd;
	FOR_ATTR(a, (char *)g + GENL_HDRLEN, (int)(r->nlmsg_len - NLMSG_LENGTH(GENL_HDRLEN))) {
		switch (ATYPE(a)) {
		case NL80211_ATTR_IFINDEX: ev->ifindex = *(int *)ADATA(a); break;
		case NL80211_ATTR_STATUS_CODE: ev->status = *(uint16_t *)ADATA(a); break;
		case NL80211_ATTR_REASON_CODE: ev->reason = *(uint16_t *)ADATA(a); break;
		case NL80211_ATTR_MAC: if (ALEN(a) == 6) memcpy(ev->mac, ADATA(a), 6); break;
		case NL80211_ATTR_DISCONNECTED_BY_AP: ev->by_ap = 1; break;
		}
	}
	return 1;
}

/* ---------------- test AP helpers ---------------- */
int zl_wifi_set_type(struct zl_wifi *w, int ifindex, uint32_t iftype)
{
	struct msg m; m_init(&m, w->family, NL80211_CMD_SET_INTERFACE, 0);
	put32(&m, NL80211_ATTR_IFINDEX, (uint32_t)ifindex); put32(&m, NL80211_ATTR_IFTYPE, iftype);
	return xfer(w->fd, &m, NULL, NULL);
}
int zl_wifi_wiphy_netns(struct zl_wifi *w, uint32_t wiphy, int pid)
{
	struct msg m; m_init(&m, w->family, NL80211_CMD_SET_WIPHY_NETNS, 0);
	put32(&m, NL80211_ATTR_WIPHY, wiphy); put32(&m, NL80211_ATTR_PID, (uint32_t)pid);
	return xfer(w->fd, &m, NULL, NULL);
}
int zl_wifi_start_ap(struct zl_wifi *w, int ifindex, const uint8_t *head, int hl, const uint8_t *tail, int tl, const char *ssid, uint32_t freq)
{
	return zl_wifi_start_ap_rsn(w, ifindex, head, hl, tail, tl, ssid, freq, 0);
}
int zl_wifi_start_ap_rsn(struct zl_wifi *w, int ifindex, const uint8_t *head, int hl, const uint8_t *tail, int tl, const char *ssid, uint32_t freq, int wpa2)
{
	struct msg m; m_init(&m, w->family, NL80211_CMD_START_AP, 0);
	put32(&m, NL80211_ATTR_IFINDEX, (uint32_t)ifindex);
	put(&m, NL80211_ATTR_BEACON_HEAD, head, (size_t)hl);
	put(&m, NL80211_ATTR_BEACON_TAIL, tail, (size_t)tl);
	put32(&m, NL80211_ATTR_BEACON_INTERVAL, 100); put32(&m, NL80211_ATTR_DTIM_PERIOD, 2);
	put(&m, NL80211_ATTR_SSID, ssid, strlen(ssid));
	put32(&m, NL80211_ATTR_HIDDEN_SSID, NL80211_HIDDEN_SSID_NOT_IN_USE);
	put32(&m, NL80211_ATTR_AUTH_TYPE, NL80211_AUTHTYPE_OPEN_SYSTEM);
	put32(&m, NL80211_ATTR_WIPHY_FREQ, freq); put32(&m, NL80211_ATTR_CHANNEL_WIDTH, NL80211_CHAN_WIDTH_20_NOHT);
	put32(&m, NL80211_ATTR_CENTER_FREQ1, freq);
	if (wpa2) put_rsn(&m, NULL, 0, 0);
	return xfer(w->fd, &m, NULL, NULL);
}
/* mgmt frames (auth, assoc ...) isi socket pe aayenge (w->fd ke portid pe); match = frame ke shuru ke bytes */
int zl_wifi_register_frame(struct zl_wifi *w, int ifindex, uint16_t type)
{
	struct msg m; m_init(&m, w->family, NL80211_CMD_REGISTER_FRAME, 0);
	put32(&m, NL80211_ATTR_IFINDEX, (uint32_t)ifindex); put16(&m, NL80211_ATTR_FRAME_TYPE, type);
	put(&m, NL80211_ATTR_FRAME_MATCH, NULL, 0);
	return xfer(w->fd, &m, NULL, NULL);
}
int zl_wifi_send_frame(struct zl_wifi *w, int ifindex, const uint8_t *f, int len)
{
	struct msg m; m_init(&m, w->family, NL80211_CMD_FRAME, 0);
	put32(&m, NL80211_ATTR_IFINDEX, (uint32_t)ifindex); put(&m, NL80211_ATTR_FRAME, f, (size_t)len);
	putflag(&m, NL80211_ATTR_DONT_WAIT_FOR_ACK);
	return xfer(w->fd, &m, NULL, NULL);
}
int zl_wifi_recv_frame(struct zl_wifi *w, uint8_t *f, int cap)
{
	static char buf[65536];
	ssize_t n = recv(w->fd, buf, sizeof buf, MSG_DONTWAIT);
	if (n < 0) return errno == EAGAIN ? 0 : -errno;
	struct nlmsghdr *r = (void *)buf;
	if (!NLMSG_OK(r, (unsigned)n) || r->nlmsg_type != w->family) return 0;
	struct genlmsghdr *g = NLMSG_DATA(r);
	if (g->cmd != NL80211_CMD_FRAME) return 0;
	FOR_ATTR(a, (char *)g + GENL_HDRLEN, (int)(r->nlmsg_len - NLMSG_LENGTH(GENL_HDRLEN)))
		if (ATYPE(a) == NL80211_ATTR_FRAME) { int l = ALEN(a) < cap ? ALEN(a) : cap; memcpy(f, ADATA(a), (size_t)l); return l; }
	return 0;
}
int zl_wifi_new_station(struct zl_wifi *w, int ifindex, const uint8_t *mac, uint16_t aid, uint16_t capab, const uint8_t *rates, int nr, uint16_t listen)
{
	return zl_wifi_new_station2(w, ifindex, mac, aid, capab, rates, nr, listen, 1);
}
int zl_wifi_new_station2(struct zl_wifi *w, int ifindex, const uint8_t *mac, uint16_t aid, uint16_t capab, const uint8_t *rates, int nr, uint16_t listen, int authorized)
{
	struct msg m; m_init(&m, w->family, NL80211_CMD_NEW_STATION, 0);
	put32(&m, NL80211_ATTR_IFINDEX, (uint32_t)ifindex); put(&m, NL80211_ATTR_MAC, mac, 6);
	put16(&m, NL80211_ATTR_STA_AID, aid); put16(&m, NL80211_ATTR_STA_CAPABILITY, capab);
	put(&m, NL80211_ATTR_STA_SUPPORTED_RATES, rates, (size_t)nr); put16(&m, NL80211_ATTR_STA_LISTEN_INTERVAL, listen);
	struct nl80211_sta_flag_update fu = { .mask = (1u << NL80211_STA_FLAG_AUTHENTICATED) | (1u << NL80211_STA_FLAG_ASSOCIATED) | (1u << NL80211_STA_FLAG_AUTHORIZED),
	                                      .set = (1u << NL80211_STA_FLAG_AUTHENTICATED) | (1u << NL80211_STA_FLAG_ASSOCIATED) | (authorized ? 1u << NL80211_STA_FLAG_AUTHORIZED : 0) };
	put(&m, NL80211_ATTR_STA_FLAGS2, &fu, sizeof fu);
	return xfer(w->fd, &m, NULL, NULL);
}
int zl_wifi_del_station(struct zl_wifi *w, int ifindex, const uint8_t *mac)
{
	struct msg m; m_init(&m, w->family, NL80211_CMD_DEL_STATION, 0);
	put32(&m, NL80211_ATTR_IFINDEX, (uint32_t)ifindex); if (mac) put(&m, NL80211_ATTR_MAC, mac, 6);
	return xfer(w->fd, &m, NULL, NULL);
}
