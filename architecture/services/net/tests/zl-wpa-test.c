/* zl-wpa-test: WPA2 crypto ke standard test vectors, aur 4-way handshake dono taraf (bina radio).
 * PC pe chalta hai, root nahi chahiye. Exit code = FAIL ki ginti. */
#include "zl_wpa.h"
#include <stdio.h>
#include <string.h>

static int fails;
static void hex(const char *h, uint8_t *o) { for (size_t i = 0; i < strlen(h) / 2; i++) { unsigned v; sscanf(h + 2 * i, "%2x", &v); o[i] = (uint8_t)v; } }
static int eq(const uint8_t *a, const char *h) { uint8_t b[128]; hex(h, b); return !memcmp(a, b, strlen(h) / 2); }
static void check(const char *name, int ok) { printf("%s %s\n", ok ? "PASS" : "FAIL", name); fails += !ok; }

int main(void)
{
	uint8_t o[128];
	zl_sha1("abc", 3, o); check("SHA-1(\"abc\") (FIPS 180-4)", eq(o, "a9993e364706816aba3e25717850c26c9cd0d89d"));
	const char *m = "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";
	zl_sha1(m, strlen(m), o); check("SHA-1 do block wala (FIPS 180-4)", eq(o, "84983e441c3bd26ebaae4aa1f95129e5e54670f1"));
	uint8_t k[20]; memset(k, 0x0b, 20);
	zl_hmac_sha1(k, 20, "Hi There", 8, o); check("HMAC-SHA1 (RFC 2202 case 1)", eq(o, "b617318655057264e28bc0b6fb378c8ef146be00"));
	uint8_t k80[80]; memset(k80, 0xaa, 80);
	zl_hmac_sha1(k80, 80, "Test Using Larger Than Block-Size Key - Hash Key First", 54, o); check("HMAC-SHA1 bada key (RFC 2202 case 6)", eq(o, "aa4ae5e15272d00e95705637ce8a3b55ed402112"));
	zl_pbkdf2_sha1("password", (const uint8_t *)"salt", 4, 1, o, 20); check("PBKDF2 1 iteration (RFC 6070)", eq(o, "0c60c80f961f0e71f3a9b524af6012062fe037a6"));
	zl_pbkdf2_sha1("password", (const uint8_t *)"salt", 4, 4096, o, 20); check("PBKDF2 4096 (RFC 6070)", eq(o, "4b007901b765489abead49d926f721d065a429c1"));
	zl_pbkdf2_sha1("password", (const uint8_t *)"IEEE", 4, 4096, o, 32); check("WPA PSK: \"password\" + SSID \"IEEE\" (802.11i H.4)", eq(o, "f42c6fc52df0ebef9ebb4b90b38a5f902e83fe1b135a70e23aed762e9710a12e"));
	zl_prf_sha1(k, 20, "prefix", (const uint8_t *)"Hi There", 8, o, 64);
	check("802.11 PRF-512 (802.11i H.3)", eq(o, "bcd4c650b30b9684951829e0d75f9d54b862175ed9f00606e17d8da35402ffee75df78c3d31e0f889f012120c0862beb67753e7439ae242edb8373698356cf5a"));
	uint8_t key[16], pt[16], ct[16], back[16]; hex("000102030405060708090a0b0c0d0e0f", key); hex("00112233445566778899aabbccddeeff", pt);
	zl_aes128_encrypt(key, pt, ct); check("AES-128 encrypt (FIPS-197 C.1)", eq(ct, "69c4e0d86a7b0430d8cdb78070b4c55a"));
	zl_aes128_decrypt(key, ct, back); check("AES-128 decrypt wapas", !memcmp(back, pt, 16));
	uint8_t w[24], u[16]; zl_aes_wrap(key, pt, 16, w); check("AES key wrap (RFC 3394 4.1)", eq(w, "1fa68b0a8112b447aef34bd8fb5a7b829d3e862371d2cfe5"));
	check("AES key unwrap wapas", !zl_aes_unwrap(key, w, 24, u) && !memcmp(u, pt, 16));
	w[3] ^= 1; check("unwrap: badla hua data mana", zl_aes_unwrap(key, w, 24, u) != 0);
	/* 4-way handshake, bina radio: AP aur phone ek hi password se; phir galat password */
	uint8_t pmk[32], aa[6] = { 2, 0, 0, 0, 1, 0 }, spa[6] = { 2, 0, 0, 0, 0, 0 }, gtk[16];
	for (int i = 0; i < 16; i++) gtk[i] = (uint8_t)(0x40 + i);
	zl_wpa_pmk("zerolag123", "zl-test-wpa", pmk);
	struct zl_wpa ap, st; uint8_t f1[256], f2[256], f3[256], f4[256]; int l1, l2, l3, l4;
	zl_wpa_ap_init(&ap, pmk, aa, spa, gtk, 1); zl_wpa_sta_init(&st, pmk, aa, spa);
	int r1 = zl_wpa_ap_msg1(&ap, f1, &l1), r2 = zl_wpa_sta_rx(&st, f1, l1, f2, &l2), r3 = zl_wpa_ap_rx(&ap, f2, l2, f3, &l3);
	int r4 = zl_wpa_sta_rx(&st, f3, l3, f4, &l4), r5 = zl_wpa_ap_rx(&ap, f4, l4, f1, &l1);
	check("4-way handshake: msg1..4, dono ka PTK ek, GTK (index 1) phone tak pahuncha",
	      r1 == ZL_WPA_REPLY && r2 == ZL_WPA_REPLY && r3 == ZL_WPA_REPLY && r4 == ZL_WPA_DONE && r5 == ZL_WPA_DONE &&
	      !memcmp(ap.ptk, st.ptk, 48) && st.gtk_len == 16 && st.gtk_idx == 1 && !memcmp(st.gtk, gtk, 16));
	check("replay: msg3 dobara mana", zl_wpa_sta_rx(&st, f3, l3, f4, &l4) < 0);
	uint8_t bad[32]; zl_wpa_pmk("galat-password", "zl-test-wpa", bad);
	zl_wpa_ap_init(&ap, pmk, aa, spa, gtk, 1); zl_wpa_sta_init(&st, bad, aa, spa);
	zl_wpa_ap_msg1(&ap, f1, &l1); zl_wpa_sta_rx(&st, f1, l1, f2, &l2);
	check("galat password: AP ko msg2 ka MIC nahi mila, msg3 nahi", zl_wpa_ap_rx(&ap, f2, l2, f3, &l3) == -4 && ap.mic_fail == 1 && l3 == 0);
	zl_wpa_ap_init(&ap, pmk, aa, spa, gtk, 1); zl_wpa_sta_init(&st, pmk, aa, spa);
	zl_wpa_ap_msg1(&ap, f1, &l1); zl_wpa_sta_rx(&st, f1, l1, f2, &l2); zl_wpa_ap_rx(&ap, f2, l2, f3, &l3);
	f3[100] ^= 1;
	check("badla hua msg3: phone mana karta (MIC)", zl_wpa_sta_rx(&st, f3, l3, f4, &l4) == -4);
	int crash = 0; uint8_t fz[300];
	for (int i = 0; i < 20000; i++) { int l = i % 300; for (int k = 0; k < l; k++) fz[k] = (uint8_t)(i * 31 + k * 7); if (l > 4) { fz[1] = 3; fz[4] = 2; } zl_wpa_sta_rx(&st, fz, l, f4, &l4); zl_wpa_ap_rx(&ap, fz, l, f4, &l4); }
	check("20000 kharab frames: crash nahi", !crash);
	printf("%s: %d fail\n", fails ? "FAIL" : "PASS", fails);
	return fails;
}
