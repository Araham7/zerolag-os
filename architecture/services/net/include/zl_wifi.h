/* zl_wifi.h: nl80211 (WiFi) ka chhota wrapper (src/nl80211.c). zl-netd aur tests. */
#ifndef ZL_WIFI_H
#define ZL_WIFI_H
#include <stdint.h>

struct zl_wifi { int fd, ev, family; };
struct zl_wifi_if { int ifindex; char name[16]; uint32_t wiphy, iftype, freq; uint8_t mac[6]; };
#define ZL_WIFI_OPEN 0
#define ZL_WIFI_WPA2 1
struct zl_wifi_bss { uint8_t bssid[6]; uint32_t freq; int32_t signal_mbm; char ssid[33]; int ssid_len, sec, associated; };
struct zl_wifi_ev { int cmd, ifindex, status, reason, by_ap; uint8_t mac[6]; };   /* cmd = NL80211_CMD_* */

int  zl_wifi_open(struct zl_wifi *w, int events);      /* -ENOENT: kernel mein cfg80211 nahi */
void zl_wifi_close(struct zl_wifi *w);
int  zl_wifi_ifaces(struct zl_wifi *w, struct zl_wifi_if *out, int max);
int  zl_wifi_scan(struct zl_wifi *w, int ifindex);     /* shuru; khatam = event NEW_SCAN_RESULTS */
int  zl_wifi_results(struct zl_wifi *w, int ifindex, struct zl_wifi_bss *out, int max);
int  zl_wifi_connect(struct zl_wifi *w, int ifindex, const char *ssid, const uint8_t *bssid, uint32_t freq);
int  zl_wifi_disconnect(struct zl_wifi *w, int ifindex);
/* WPA2: CONNECT mein RSN IE + ciphers, data port handshake tak band */
int  zl_wifi_connect_rsn(struct zl_wifi *w, int ifindex, const char *ssid, const uint8_t *bssid, uint32_t freq, const uint8_t *rsn_ie, int rsn_len);
int  zl_wifi_new_key(struct zl_wifi *w, int ifindex, const uint8_t *mac, int idx, const uint8_t *key, int klen, const uint8_t *seq);
int  zl_wifi_default_key(struct zl_wifi *w, int ifindex, int idx);
int  zl_wifi_authorize(struct zl_wifi *w, int ifindex, const uint8_t *mac);
int  zl_wifi_event(struct zl_wifi *w, struct zl_wifi_ev *ev);   /* 1 = ev bhara, 0 = kuch nahi */
/* test AP (bina hostapd, khula network) */
int  zl_wifi_set_type(struct zl_wifi *w, int ifindex, uint32_t iftype);
int  zl_wifi_wiphy_netns(struct zl_wifi *w, uint32_t wiphy, int pid);
int  zl_wifi_start_ap(struct zl_wifi *w, int ifindex, const uint8_t *head, int hl, const uint8_t *tail, int tl, const char *ssid, uint32_t freq);
int  zl_wifi_start_ap_rsn(struct zl_wifi *w, int ifindex, const uint8_t *head, int hl, const uint8_t *tail, int tl, const char *ssid, uint32_t freq, int wpa2);
int  zl_wifi_stop_ap(struct zl_wifi *w, int ifindex);
int  zl_wifi_new_station2(struct zl_wifi *w, int ifindex, const uint8_t *mac, uint16_t aid, uint16_t capab, const uint8_t *rates, int nr, uint16_t listen, int authorized);
int  zl_wifi_register_frame(struct zl_wifi *w, int ifindex, uint16_t type);
int  zl_wifi_send_frame(struct zl_wifi *w, int ifindex, const uint8_t *f, int len);
int  zl_wifi_recv_frame(struct zl_wifi *w, uint8_t *f, int cap);
int  zl_wifi_new_station(struct zl_wifi *w, int ifindex, const uint8_t *mac, uint16_t aid, uint16_t capab, const uint8_t *rates, int nr, uint16_t listen);
int  zl_wifi_del_station(struct zl_wifi *w, int ifindex, const uint8_t *mac);
#endif
