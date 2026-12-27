/* zl_wpa.h: WPA2-PSK (CCMP) ka 4-way handshake aur uski crypto (src/wpa_crypto.c, src/wpa.c) */
#ifndef ZL_WPA_H
#define ZL_WPA_H
#include <stddef.h>
#include <stdint.h>

void zl_sha1(const void *d, size_t l, uint8_t out[20]);
void zl_hmac_sha1(const uint8_t *key, size_t kl, const void *d, size_t l, uint8_t out[20]);
void zl_hmac_sha1_v(const uint8_t *key, size_t kl, int n, const void *const *v, const size_t *len, uint8_t out[20]);
void zl_pbkdf2_sha1(const char *pw, const uint8_t *salt, size_t sl, int iter, uint8_t *out, size_t ol);
void zl_prf_sha1(const uint8_t *k, size_t kl, const char *label, const uint8_t *b, size_t bl, uint8_t *out, size_t ol);
void zl_aes128_encrypt(const uint8_t key[16], const uint8_t in[16], uint8_t out[16]);
void zl_aes128_decrypt(const uint8_t key[16], const uint8_t in[16], uint8_t out[16]);
int  zl_aes_wrap(const uint8_t kek[16], const uint8_t *in, size_t len, uint8_t *out);
int  zl_aes_unwrap(const uint8_t kek[16], const uint8_t *in, size_t len, uint8_t *out);


/* ---- 4-way handshake (src/wpa.c), WPA2-PSK, CCMP, key descriptor version 2 ---- */
#define ZL_WPA_RSN_IE_LEN 22
extern const uint8_t zl_wpa_rsn_ie[ZL_WPA_RSN_IE_LEN];     /* WPA2-PSK, CCMP pairwise + group */
struct zl_wpa {
	uint8_t pmk[32], aa[6], spa[6], anonce[32], snonce[32];
	uint8_t ptk[48];                 /* KCK 0..15, KEK 16..31, TK 32..47 */
	uint8_t gtk[32]; int gtk_len, gtk_idx; uint8_t gtk_rsc[6];
	uint64_t replay; int have_replay, state;
	int mic_fail;                    /* galat password ka nishaan (dono taraf MIC nahi mila) */
};
enum { ZL_WPA_NONE = 0, ZL_WPA_REPLY = 1, ZL_WPA_DONE = 2 };   /* rx ke natije; <0 = galat/kharab frame */
void zl_wpa_pmk(const char *passphrase, const char *ssid, uint8_t pmk[32]);
/* phone (supplicant): AP ka EAPOL-Key frame lo, jawab out mein. DONE = msg4 bheja, keys (TK, GTK) taiyaar */
void zl_wpa_sta_init(struct zl_wpa *w, const uint8_t pmk[32], const uint8_t aa[6], const uint8_t spa[6]);
int  zl_wpa_sta_rx(struct zl_wpa *w, const uint8_t *f, int len, uint8_t *out, int *olen);
/* AP (authenticator, tests ke liye): msg1 banao; msg2 pe msg3; msg4 pe DONE */
void zl_wpa_ap_init(struct zl_wpa *w, const uint8_t pmk[32], const uint8_t aa[6], const uint8_t spa[6], const uint8_t gtk[16], int gtk_idx);
int  zl_wpa_ap_msg1(struct zl_wpa *w, uint8_t *out, int *olen);
int  zl_wpa_ap_rx(struct zl_wpa *w, const uint8_t *f, int len, uint8_t *out, int *olen);
#endif
