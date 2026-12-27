/* wpa_crypto.c: WPA2-PSK ke liye chhoti crypto, bina OpenSSL. Sab standard ke test vectors se jaanchi
 * (tests/zl-wpa-test.c): SHA-1 (FIPS 180-4), HMAC-SHA1 (RFC 2202), PBKDF2 (RFC 6070), 802.11 PRF,
 * AES-128 (FIPS-197) aur AES key wrap (RFC 3394). Sirf 4-way handshake ke chhote data ke liye; WiFi
 * ka asli data encryption (CCMP) kernel/hardware karta hai.
 */
#include "zl_wpa.h"
#include <string.h>

/* ---------------- SHA-1 ---------------- */
struct sha1 { uint32_t h[5]; uint64_t n; uint8_t b[64]; size_t bl; };
#define ROL(x, n) (((x) << (n)) | ((x) >> (32 - (n))))
static void sha1_block(struct sha1 *s, const uint8_t *p)
{
	uint32_t w[80], a = s->h[0], b = s->h[1], c = s->h[2], d = s->h[3], e = s->h[4];
	for (int i = 0; i < 16; i++) w[i] = (uint32_t)p[4 * i] << 24 | (uint32_t)p[4 * i + 1] << 16 | (uint32_t)p[4 * i + 2] << 8 | p[4 * i + 3];
	for (int i = 16; i < 80; i++) w[i] = ROL(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
	for (int i = 0; i < 80; i++) {
		uint32_t f, k;
		if (i < 20) { f = (b & c) | (~b & d); k = 0x5A827999; }
		else if (i < 40) { f = b ^ c ^ d; k = 0x6ED9EBA1; }
		else if (i < 60) { f = (b & c) | (b & d) | (c & d); k = 0x8F1BBCDC; }
		else { f = b ^ c ^ d; k = 0xCA62C1D6; }
		uint32_t t = ROL(a, 5) + f + e + k + w[i]; e = d; d = c; c = ROL(b, 30); b = a; a = t;
	}
	s->h[0] += a; s->h[1] += b; s->h[2] += c; s->h[3] += d; s->h[4] += e;
}
static void sha1_init(struct sha1 *s) { static const uint32_t h[5] = { 0x67452301, 0xEFCDAB89, 0x98BADCFE, 0x10325476, 0xC3D2E1F0 }; memcpy(s->h, h, sizeof h); s->n = 0; s->bl = 0; }
static void sha1_add(struct sha1 *s, const void *d, size_t l)
{
	const uint8_t *p = d; s->n += l;
	while (l) { size_t k = 64 - s->bl; if (k > l) k = l; memcpy(s->b + s->bl, p, k); s->bl += k; p += k; l -= k; if (s->bl == 64) { sha1_block(s, s->b); s->bl = 0; } }
}
static void sha1_end(struct sha1 *s, uint8_t out[20])
{
	uint64_t bits = s->n * 8; uint8_t pad = 0x80, z = 0;
	sha1_add(s, &pad, 1); while (s->bl != 56) sha1_add(s, &z, 1);
	uint8_t L[8]; for (int i = 0; i < 8; i++) L[i] = (uint8_t)(bits >> (56 - 8 * i));
	sha1_add(s, L, 8);
	for (int i = 0; i < 5; i++) { out[4 * i] = (uint8_t)(s->h[i] >> 24); out[4 * i + 1] = (uint8_t)(s->h[i] >> 16); out[4 * i + 2] = (uint8_t)(s->h[i] >> 8); out[4 * i + 3] = (uint8_t)s->h[i]; }
}
void zl_sha1(const void *d, size_t l, uint8_t out[20]) { struct sha1 s; sha1_init(&s); sha1_add(&s, d, l); sha1_end(&s, out); }

/* HMAC-SHA1: kai tukdon pe (v[i], l[i]) */
void zl_hmac_sha1_v(const uint8_t *key, size_t kl, int n, const void *const *v, const size_t *len, uint8_t out[20])
{
	uint8_t k[64] = { 0 }, ip[64], op[64], ih[20];
	if (kl > 64) zl_sha1(key, kl, k); else memcpy(k, key, kl);
	for (int i = 0; i < 64; i++) { ip[i] = k[i] ^ 0x36; op[i] = k[i] ^ 0x5c; }
	struct sha1 s; sha1_init(&s); sha1_add(&s, ip, 64); for (int i = 0; i < n; i++) sha1_add(&s, v[i], len[i]); sha1_end(&s, ih);
	sha1_init(&s); sha1_add(&s, op, 64); sha1_add(&s, ih, 20); sha1_end(&s, out);
	memset(k, 0, sizeof k); memset(ip, 0, sizeof ip); memset(op, 0, sizeof op);
}
void zl_hmac_sha1(const uint8_t *key, size_t kl, const void *d, size_t l, uint8_t out[20]) { const void *v[1] = { d }; zl_hmac_sha1_v(key, kl, 1, v, &l, out); }

void zl_pbkdf2_sha1(const char *pw, const uint8_t *salt, size_t sl, int iter, uint8_t *out, size_t ol)
{
	size_t pl = strlen(pw);
	for (uint32_t blk = 1; ol; blk++) {
		uint8_t be[4] = { (uint8_t)(blk >> 24), (uint8_t)(blk >> 16), (uint8_t)(blk >> 8), (uint8_t)blk }, u[20], t[20];
		const void *v[2] = { salt, be }; size_t l[2] = { sl, 4 };
		zl_hmac_sha1_v((const uint8_t *)pw, pl, 2, v, l, u); memcpy(t, u, 20);
		for (int i = 1; i < iter; i++) { zl_hmac_sha1((const uint8_t *)pw, pl, u, 20, u); for (int k = 0; k < 20; k++) t[k] ^= u[k]; }
		size_t c = ol < 20 ? ol : 20; memcpy(out, t, c); out += c; ol -= c;
	}
}

/* IEEE 802.11 PRF: HMAC-SHA1(K, A || 0 || B || i), i = 0, 1, ... */
void zl_prf_sha1(const uint8_t *k, size_t kl, const char *label, const uint8_t *b, size_t bl, uint8_t *out, size_t ol)
{
	uint8_t zero = 0, h[20];
	for (uint8_t i = 0; ol; i++) {
		const void *v[4] = { label, &zero, b, &i }; size_t l[4] = { strlen(label), 1, bl, 1 };
		zl_hmac_sha1_v(k, kl, 4, v, l, h);
		size_t c = ol < 20 ? ol : 20; memcpy(out, h, c); out += c; ol -= c;
	}
}

/* ---------------- AES-128 ---------------- */
static const uint8_t SB[256] = {
	0x63,0x7c,0x77,0x7b,0xf2,0x6b,0x6f,0xc5,0x30,0x01,0x67,0x2b,0xfe,0xd7,0xab,0x76,0xca,0x82,0xc9,0x7d,0xfa,0x59,0x47,0xf0,0xad,0xd4,0xa2,0xaf,0x9c,0xa4,0x72,0xc0,
	0xb7,0xfd,0x93,0x26,0x36,0x3f,0xf7,0xcc,0x34,0xa5,0xe5,0xf1,0x71,0xd8,0x31,0x15,0x04,0xc7,0x23,0xc3,0x18,0x96,0x05,0x9a,0x07,0x12,0x80,0xe2,0xeb,0x27,0xb2,0x75,
	0x09,0x83,0x2c,0x1a,0x1b,0x6e,0x5a,0xa0,0x52,0x3b,0xd6,0xb3,0x29,0xe3,0x2f,0x84,0x53,0xd1,0x00,0xed,0x20,0xfc,0xb1,0x5b,0x6a,0xcb,0xbe,0x39,0x4a,0x4c,0x58,0xcf,
	0xd0,0xef,0xaa,0xfb,0x43,0x4d,0x33,0x85,0x45,0xf9,0x02,0x7f,0x50,0x3c,0x9f,0xa8,0x51,0xa3,0x40,0x8f,0x92,0x9d,0x38,0xf5,0xbc,0xb6,0xda,0x21,0x10,0xff,0xf3,0xd2,
	0xcd,0x0c,0x13,0xec,0x5f,0x97,0x44,0x17,0xc4,0xa7,0x7e,0x3d,0x64,0x5d,0x19,0x73,0x60,0x81,0x4f,0xdc,0x22,0x2a,0x90,0x88,0x46,0xee,0xb8,0x14,0xde,0x5e,0x0b,0xdb,
	0xe0,0x32,0x3a,0x0a,0x49,0x06,0x24,0x5c,0xc2,0xd3,0xac,0x62,0x91,0x95,0xe4,0x79,0xe7,0xc8,0x37,0x6d,0x8d,0xd5,0x4e,0xa9,0x6c,0x56,0xf4,0xea,0x65,0x7a,0xae,0x08,
	0xba,0x78,0x25,0x2e,0x1c,0xa6,0xb4,0xc6,0xe8,0xdd,0x74,0x1f,0x4b,0xbd,0x8b,0x8a,0x70,0x3e,0xb5,0x66,0x48,0x03,0xf6,0x0e,0x61,0x35,0x57,0xb9,0x86,0xc1,0x1d,0x9e,
	0xe1,0xf8,0x98,0x11,0x69,0xd9,0x8e,0x94,0x9b,0x1e,0x87,0xe9,0xce,0x55,0x28,0xdf,0x8c,0xa1,0x89,0x0d,0xbf,0xe6,0x42,0x68,0x41,0x99,0x2d,0x0f,0xb0,0x54,0xbb,0x16 };
static uint8_t ISB[256]; static int isb_ok;
static uint8_t xt(uint8_t x) { return (uint8_t)((x << 1) ^ ((x & 0x80) ? 0x1b : 0)); }
static uint8_t mul(uint8_t a, uint8_t b) { uint8_t r = 0; while (b) { if (b & 1) r ^= a; a = xt(a); b >>= 1; } return r; }
static void expand(const uint8_t k[16], uint8_t rk[176])
{
	memcpy(rk, k, 16); uint8_t rc = 1;
	for (int i = 16; i < 176; i += 4) {
		uint8_t t[4]; memcpy(t, rk + i - 4, 4);
		if (i % 16 == 0) { uint8_t u = t[0]; t[0] = SB[t[1]] ^ rc; t[1] = SB[t[2]]; t[2] = SB[t[3]]; t[3] = SB[u]; rc = xt(rc); }
		for (int j = 0; j < 4; j++) rk[i + j] = rk[i + j - 16] ^ t[j];
	}
}
void zl_aes128_encrypt(const uint8_t key[16], const uint8_t in[16], uint8_t out[16])
{
	uint8_t rk[176], s[16]; expand(key, rk);
	for (int i = 0; i < 16; i++) s[i] = in[i] ^ rk[i];
	for (int r = 1; r <= 10; r++) {
		uint8_t t[16];
		for (int i = 0; i < 16; i++) t[i] = SB[s[(i + 4 * (i % 4)) % 16]];   /* SubBytes + ShiftRows */
		if (r < 10) for (int c = 0; c < 4; c++) {
			uint8_t *p = t + 4 * c, a0 = p[0], a1 = p[1], a2 = p[2], a3 = p[3];
			p[0] = (uint8_t)(xt(a0) ^ xt(a1) ^ a1 ^ a2 ^ a3); p[1] = (uint8_t)(a0 ^ xt(a1) ^ xt(a2) ^ a2 ^ a3);
			p[2] = (uint8_t)(a0 ^ a1 ^ xt(a2) ^ xt(a3) ^ a3); p[3] = (uint8_t)(xt(a0) ^ a0 ^ a1 ^ a2 ^ xt(a3));
		}
		for (int i = 0; i < 16; i++) s[i] = t[i] ^ rk[16 * r + i];
	}
	memcpy(out, s, 16); memset(rk, 0, sizeof rk);
}
void zl_aes128_decrypt(const uint8_t key[16], const uint8_t in[16], uint8_t out[16])
{
	if (!isb_ok) { for (int i = 0; i < 256; i++) ISB[SB[i]] = (uint8_t)i; isb_ok = 1; }
	uint8_t rk[176], s[16]; expand(key, rk);
	for (int i = 0; i < 16; i++) s[i] = in[i] ^ rk[160 + i];
	for (int r = 9; r >= 0; r--) {
		uint8_t t[16];
		for (int i = 0; i < 16; i++) t[(i + 4 * (i % 4)) % 16] = ISB[s[i]];   /* InvShiftRows + InvSubBytes */
		for (int i = 0; i < 16; i++) t[i] ^= rk[16 * r + i];
		if (r > 0) for (int c = 0; c < 4; c++) {
			uint8_t *p = t + 4 * c, a0 = p[0], a1 = p[1], a2 = p[2], a3 = p[3];
			p[0] = mul(a0, 14) ^ mul(a1, 11) ^ mul(a2, 13) ^ mul(a3, 9); p[1] = mul(a0, 9) ^ mul(a1, 14) ^ mul(a2, 11) ^ mul(a3, 13);
			p[2] = mul(a0, 13) ^ mul(a1, 9) ^ mul(a2, 14) ^ mul(a3, 11); p[3] = mul(a0, 11) ^ mul(a1, 13) ^ mul(a2, 9) ^ mul(a3, 14);
		}
		memcpy(s, t, 16);
	}
	memcpy(out, s, 16); memset(rk, 0, sizeof rk);
}

/* RFC 3394: n blocks (8 bytes) -> out (n + 1 blocks) */
int zl_aes_wrap(const uint8_t kek[16], const uint8_t *in, size_t len, uint8_t *out)
{
	if (len % 8 || len < 16) return -1;
	size_t n = len / 8; uint8_t a[8], b[16];
	memset(a, 0xa6, 8); memcpy(out + 8, in, len);
	for (int j = 0; j <= 5; j++) for (size_t i = 1; i <= n; i++) {
		memcpy(b, a, 8); memcpy(b + 8, out + 8 * i, 8); zl_aes128_encrypt(kek, b, b);
		uint64_t t = n * (uint64_t)j + i; memcpy(a, b, 8);
		for (int k = 0; k < 8; k++) a[7 - k] ^= (uint8_t)(t >> (8 * k));
		memcpy(out + 8 * i, b + 8, 8);
	}
	memcpy(out, a, 8);
	return 0;
}
int zl_aes_unwrap(const uint8_t kek[16], const uint8_t *in, size_t len, uint8_t *out)
{
	if (len % 8 || len < 24) return -1;
	size_t n = len / 8 - 1; uint8_t a[8], b[16];
	memcpy(a, in, 8); memcpy(out, in + 8, 8 * n);
	for (int j = 5; j >= 0; j--) for (size_t i = n; i >= 1; i--) {
		uint64_t t = n * (uint64_t)j + i;
		for (int k = 0; k < 8; k++) a[7 - k] ^= (uint8_t)(t >> (8 * k));
		memcpy(b, a, 8); memcpy(b + 8, out + 8 * (i - 1), 8); zl_aes128_decrypt(kek, b, b);
		memcpy(a, b, 8); memcpy(out + 8 * (i - 1), b + 8, 8);
	}
	for (int k = 0; k < 8; k++) if (a[k] != 0xa6) return -1;          /* galat KEK ya badla hua data */
	return 0;
}
