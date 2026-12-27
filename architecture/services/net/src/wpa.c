/* wpa.c: WPA2-PSK 4-way handshake (IEEE 802.11-2020 12.7.6), dono taraf. Frames = EAPOL-Key
 * (802.1X, ethertype 0x888E), jaise kernel ke packet socket pe aate hain (Ethernet header ke bina).
 *
 *   AP  -> STA  msg1: ANonce
 *   STA -> AP   msg2: SNonce + STA ka RSN IE, MIC (PTK ke KCK se)
 *   AP  -> STA  msg3: ANonce, install, GTK (KEK se AES key wrap), MIC
 *   STA -> AP   msg4: MIC  -> dono taraf TK (pairwise) aur GTK (group) kernel mein, port khula
 */
#include "zl_wpa.h"
#include <string.h>
#include <sys/random.h>

const uint8_t zl_wpa_rsn_ie[ZL_WPA_RSN_IE_LEN] = { 0x30, 0x14, 0x01, 0x00, 0x00, 0x0f, 0xac, 0x04, 0x01, 0x00, 0x00, 0x0f, 0xac, 0x04,
                                                   0x01, 0x00, 0x00, 0x0f, 0xac, 0x02, 0x00, 0x00 };

/* key info bits */
#define KI_VER2    0x0002
#define KI_PAIR    0x0008
#define KI_INSTALL 0x0040
#define KI_ACK     0x0080
#define KI_MIC     0x0100
#define KI_SECURE  0x0200
#define KI_ENC     0x1000
/* offsets: EAPOL hdr 4, phir key descriptor */
#define O_TYPE 4
#define O_INFO 5
#define O_KLEN 7
#define O_REPLAY 9
#define O_NONCE 17
#define O_IV 49
#define O_RSC 65
#define O_MIC 81
#define O_DLEN 97
#define O_DATA 99

void zl_wpa_pmk(const char *pass, const char *ssid, uint8_t pmk[32]) { zl_pbkdf2_sha1(pass, (const uint8_t *)ssid, strlen(ssid), 4096, pmk, 32); }

static void derive_ptk(struct zl_wpa *w)
{
	uint8_t b[76]; int c = memcmp(w->aa, w->spa, 6) < 0;
	memcpy(b, c ? w->aa : w->spa, 6); memcpy(b + 6, c ? w->spa : w->aa, 6);
	c = memcmp(w->anonce, w->snonce, 32) < 0;
	memcpy(b + 12, c ? w->anonce : w->snonce, 32); memcpy(b + 44, c ? w->snonce : w->anonce, 32);
	zl_prf_sha1(w->pmk, 32, "Pairwise key expansion", b, sizeof b, w->ptk, 48);
}
static uint16_t be16(const uint8_t *p) { return (uint16_t)(p[0] << 8 | p[1]); }
static uint64_t be64(const uint8_t *p) { uint64_t v = 0; for (int i = 0; i < 8; i++) v = v << 8 | p[i]; return v; }
static void put16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)(v >> 8); p[1] = (uint8_t)v; }
static void put64(uint8_t *p, uint64_t v) { for (int i = 7; i >= 0; i--) { p[i] = (uint8_t)v; v >>= 8; } }

static int build(uint8_t *f, uint16_t info, uint64_t replay, const uint8_t *nonce, const uint8_t *data, int dl, const uint8_t *kck)
{
	memset(f, 0, O_DATA);
	f[0] = 2; f[1] = 3; put16(f + 2, (uint16_t)(95 + dl));        /* EAPOL v2, Key, length */
	f[O_TYPE] = 2; put16(f + O_INFO, info); put16(f + O_KLEN, (info & KI_PAIR) ? 16 : 0);
	put64(f + O_REPLAY, replay);
	if (nonce) memcpy(f + O_NONCE, nonce, 32);
	put16(f + O_DLEN, (uint16_t)dl); if (dl) memcpy(f + O_DATA, data, (size_t)dl);
	int n = O_DATA + dl;
	if (kck) { uint8_t m[20]; zl_hmac_sha1(kck, 16, f, (size_t)n, m); memcpy(f + O_MIC, m, 16); }
	return n;
}
static int mic_ok(const uint8_t *f, int len, const uint8_t *kck)
{
	uint8_t c[1024], m[20]; if (len > (int)sizeof c) return 0;
	memcpy(c, f, (size_t)len); memset(c + O_MIC, 0, 16);
	zl_hmac_sha1(kck, 16, c, (size_t)len, m);
	int d = 0; for (int i = 0; i < 16; i++) d |= m[i] ^ f[O_MIC + i];     /* barabar time ki tulna */
	return !d;
}
static int frame_ok(const uint8_t *f, int len)
{
	if (len < O_DATA || f[1] != 3 || f[O_TYPE] != 2) return 0;
	int body = be16(f + 2), dl = be16(f + O_DLEN);
	return body + 4 <= len && O_DATA + dl <= len && (be16(f + O_INFO) & 7) == 2;
}

void zl_wpa_sta_init(struct zl_wpa *w, const uint8_t pmk[32], const uint8_t aa[6], const uint8_t spa[6])
{
	memset(w, 0, sizeof *w); memcpy(w->pmk, pmk, 32); memcpy(w->aa, aa, 6); memcpy(w->spa, spa, 6);
}

int zl_wpa_sta_rx(struct zl_wpa *w, const uint8_t *f, int len, uint8_t *out, int *olen)
{
	*olen = 0;
	if (!frame_ok(f, len)) return -1;
	uint16_t info = be16(f + O_INFO); uint64_t rc = be64(f + O_REPLAY);
	if (!(info & KI_PAIR) || !(info & KI_ACK)) return -1;
	/* replay counter hamesha badhna chahiye: dobara aaya msg3 keys dobara na lagwaye (KRACK jaisa hamla) */
	if (w->have_replay && rc <= w->replay) return -2;
	if (!(info & KI_MIC)) {                                   /* msg1 */
		memcpy(w->anonce, f + O_NONCE, 32);
		if (getrandom(w->snonce, 32, 0) != 32) return -3;
		derive_ptk(w);
		w->replay = rc; w->have_replay = 1; w->state = 1;
		*olen = build(out, KI_VER2 | KI_PAIR | KI_MIC, rc, w->snonce, zl_wpa_rsn_ie, ZL_WPA_RSN_IE_LEN, w->ptk);
		return ZL_WPA_REPLY;
	}
	/* msg3 */
	if (w->state < 1 || !(info & KI_INSTALL) || !(info & KI_ENC) || memcmp(f + O_NONCE, w->anonce, 32)) return -1;
	if (!mic_ok(f, len, w->ptk)) { w->mic_fail++; return -4; }
	int dl = be16(f + O_DLEN); uint8_t kd[512];
	if (dl < 24 || dl > (int)sizeof kd || dl % 8 || zl_aes_unwrap(w->ptk + 16, f + O_DATA, (size_t)dl, kd)) return -5;
	int pl = dl - 8; w->gtk_len = 0;
	for (int i = 0; i + 2 <= pl; ) {                          /* KDEs: RSN IE aur GTK (dd .. 00 0f ac 01) */
		int id = kd[i], l = kd[i + 1];
		if (id == 0xdd && l == 0) break;                      /* padding */
		if (i + 2 + l > pl) break;
		if (id == 0xdd && l >= 6 + 16 && !memcmp(kd + i + 2, "\x00\x0f\xac\x01", 4)) {
			w->gtk_idx = kd[i + 6] & 3; w->gtk_len = l - 6; if (w->gtk_len > 32) w->gtk_len = 32;
			memcpy(w->gtk, kd + i + 8, (size_t)w->gtk_len);
		}
		i += 2 + l;
	}
	memset(kd, 0, sizeof kd);
	if (!w->gtk_len) return -6;
	memcpy(w->gtk_rsc, f + O_RSC, 6);
	w->replay = rc; w->state = 2;
	*olen = build(out, KI_VER2 | KI_PAIR | KI_MIC | KI_SECURE, rc, NULL, NULL, 0, w->ptk);
	return ZL_WPA_DONE;
}

void zl_wpa_ap_init(struct zl_wpa *w, const uint8_t pmk[32], const uint8_t aa[6], const uint8_t spa[6], const uint8_t gtk[16], int gtk_idx)
{
	memset(w, 0, sizeof *w); memcpy(w->pmk, pmk, 32); memcpy(w->aa, aa, 6); memcpy(w->spa, spa, 6);
	memcpy(w->gtk, gtk, 16); w->gtk_len = 16; w->gtk_idx = gtk_idx;
}
int zl_wpa_ap_msg1(struct zl_wpa *w, uint8_t *out, int *olen)
{
	if (getrandom(w->anonce, 32, 0) != 32) return -3;
	w->replay++; w->state = 1;
	*olen = build(out, KI_VER2 | KI_PAIR | KI_ACK, w->replay, w->anonce, NULL, 0, NULL);
	return ZL_WPA_REPLY;
}
int zl_wpa_ap_rx(struct zl_wpa *w, const uint8_t *f, int len, uint8_t *out, int *olen)
{
	*olen = 0;
	if (!frame_ok(f, len)) return -1;
	uint16_t info = be16(f + O_INFO);
	if (!(info & KI_MIC) || (info & KI_ACK) || be64(f + O_REPLAY) != w->replay) return -2;
	if (w->state == 1) {                                      /* msg2: SNonce se PTK, MIC jaancho */
		memcpy(w->snonce, f + O_NONCE, 32); derive_ptk(w);
		if (!mic_ok(f, len, w->ptk)) { w->mic_fail++; return -4; }   /* galat password */
		uint8_t kd[64]; int n = 0;
		memcpy(kd, zl_wpa_rsn_ie, ZL_WPA_RSN_IE_LEN); n += ZL_WPA_RSN_IE_LEN;
		kd[n++] = 0xdd; kd[n++] = 6 + 16; kd[n++] = 0; kd[n++] = 0x0f; kd[n++] = 0xac; kd[n++] = 1; kd[n++] = (uint8_t)(w->gtk_idx & 3); kd[n++] = 0;
		memcpy(kd + n, w->gtk, 16); n += 16;
		kd[n++] = 0xdd; while (n % 8) kd[n++] = 0;               /* padding, 8 ke multiple tak */
		uint8_t wr[80]; zl_aes_wrap(w->ptk + 16, kd, (size_t)n, wr);
		w->replay++; w->state = 2;
		*olen = build(out, KI_VER2 | KI_PAIR | KI_INSTALL | KI_ACK | KI_MIC | KI_SECURE | KI_ENC, w->replay, w->anonce, wr, n + 8, w->ptk);
		return ZL_WPA_REPLY;
	}
	if (w->state == 2) {                                      /* msg4 */
		if (!mic_ok(f, len, w->ptk)) { w->mic_fail++; return -4; }
		w->state = 3;
		return ZL_WPA_DONE;
	}
	return -1;
}
