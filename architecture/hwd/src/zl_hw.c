/* zl_hw.c: formats, schema hash (SHA-256), sample print. API: ../include/zl_hw.h */
#include "zl_hw.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const struct { const char *name, *schema; size_t size; } fmts[] = {
	[ZL_FMT_NONE] = { "none", "", 0 },
	[ZL_FMT_VEC3_F32] = { "vec3_f32", "zl.vec3/1{x:f32,y:f32,z:f32}", sizeof(struct zl_hw_vec3) },
	[ZL_FMT_F32] = { "f32", "zl.scalar/1{v:f32}", sizeof(struct zl_hw_f32) },
	[ZL_FMT_PCM_S16_48K_1MS] = { "pcm_s16_48k", "zl.pcm/1{rate:48000,ch:1,fmt:s16,frames:48}", sizeof(struct zl_hw_pcm) },
	[ZL_FMT_GPS] = { "gps", "zl.gps/1{lat:f64,lon:f64,alt:f64,fix:u32,sats:u32}", sizeof(struct zl_hw_gps) },
	[ZL_FMT_PCM_S16_48K_1MS_STEREO] = { "pcm_s16_48k_stereo", "zl.pcm/1{rate:48000,ch:2,fmt:s16,frames:48,interleaved}", sizeof(struct zl_hw_pcm2) },
	[ZL_FMT_GPIO] = { "gpio", "zl.gpio/1{value:u32,edge:u32,line_seqno:u32,dropped:u32}", sizeof(struct zl_hw_gpio) },
	[ZL_FMT_ORIENT] = { "orient", "zl.orient/1{qw:f32,qx:f32,qy:f32,qz:f32,roll:f32,pitch:f32,yaw:f32,flags:u32}", sizeof(struct zl_hw_orient) },
};
#define NFMT (int)(sizeof fmts / sizeof fmts[0])

int zl_hw_format_parse(const char *name)
{
	for (int i = 1; i < NFMT; i++) if (!strcmp(fmts[i].name, name)) return i;
	return -1;
}
const char *zl_hw_format_name(int f) { return f > 0 && f < NFMT ? fmts[f].name : "?"; }
size_t zl_hw_format_size(int f) { return f > 0 && f < NFMT ? fmts[f].size : 0; }
const char *zl_hw_format_schema(int f) { return f > 0 && f < NFMT ? fmts[f].schema : ""; }

/* ---- SHA-256 (FIPS 180-4), chhota version ---- */
static const uint32_t K[64] = {
	0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,
	0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,
	0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,
	0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
	0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,
	0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2 };
#define ROR(x, n) (((x) >> (n)) | ((x) << (32 - (n))))
static void blk(uint32_t h[8], const uint8_t *p)
{
	uint32_t w[64];
	for (int i = 0; i < 16; i++) w[i] = (uint32_t)p[4 * i] << 24 | (uint32_t)p[4 * i + 1] << 16 | (uint32_t)p[4 * i + 2] << 8 | p[4 * i + 3];
	for (int i = 16; i < 64; i++) {
		uint32_t s0 = ROR(w[i - 15], 7) ^ ROR(w[i - 15], 18) ^ (w[i - 15] >> 3);
		uint32_t s1 = ROR(w[i - 2], 17) ^ ROR(w[i - 2], 19) ^ (w[i - 2] >> 10);
		w[i] = w[i - 16] + s0 + w[i - 7] + s1;
	}
	uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], k = h[7];
	for (int i = 0; i < 64; i++) {
		uint32_t t1 = k + (ROR(e, 6) ^ ROR(e, 11) ^ ROR(e, 25)) + ((e & f) ^ (~e & g)) + K[i] + w[i];
		uint32_t t2 = (ROR(a, 2) ^ ROR(a, 13) ^ ROR(a, 22)) + ((a & b) ^ (a & c) ^ (b & c));
		k = g; g = f; f = e; e = d + t1; d = c; c = b; b = a; a = t1 + t2;
	}
	h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e; h[5] += f; h[6] += g; h[7] += k;
}
void zl_hw_sha256(const void *data, size_t len, uint8_t out[32])
{
	uint32_t h[8] = { 0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19 };
	const uint8_t *p = data;
	size_t n = len;
	while (n >= 64) { blk(h, p); p += 64; n -= 64; }
	uint8_t t[128] = { 0 };
	memcpy(t, p, n); t[n] = 0x80;
	size_t tl = n < 56 ? 64 : 128;
	uint64_t bits = (uint64_t)len * 8;
	for (int i = 0; i < 8; i++) t[tl - 1 - i] = (uint8_t)(bits >> (8 * i));
	blk(h, t); if (tl == 128) blk(h, t + 64);
	for (int i = 0; i < 8; i++) { out[4 * i] = h[i] >> 24; out[4 * i + 1] = h[i] >> 16; out[4 * i + 2] = h[i] >> 8; out[4 * i + 3] = (uint8_t)h[i]; }
}

uint64_t zl_hw_schema_hash(int fmt, const char *unit)
{
	char s[160];
	int l = snprintf(s, sizeof s, "%sunit=%s", zl_hw_format_schema(fmt), unit ? unit : "");
	uint8_t d[32];
	zl_hw_sha256(s, (size_t)l, d);
	uint64_t v = 0;
	for (int i = 0; i < 8; i++) v |= (uint64_t)d[i] << (8 * i);
	return v;
}

int zl_hw_format_print(int fmt, const void *p, size_t len, char *out, size_t cap)
{
	if (len < zl_hw_format_size(fmt)) return snprintf(out, cap, "(chhota sample: %zu bytes)", len);
	switch (fmt) {
	case ZL_FMT_VEC3_F32: { const struct zl_hw_vec3 *v = p; return snprintf(out, cap, "x %+8.4f  y %+8.4f  z %+8.4f", v->x, v->y, v->z); }
	case ZL_FMT_F32: { const struct zl_hw_f32 *v = p; return snprintf(out, cap, "%.3f", v->v); }
	case ZL_FMT_PCM_S16_48K_1MS: {
		const struct zl_hw_pcm *v = p; int mx = 0;
		for (int i = 0; i < ZL_HW_PCM_FRAMES; i++) { int a = v->s[i] < 0 ? -v->s[i] : v->s[i]; if (a > mx) mx = a; }
		return snprintf(out, cap, "48 frames, peak %d, pehla %d", mx, v->s[0]);
	}
	case ZL_FMT_PCM_S16_48K_1MS_STEREO: {
		const struct zl_hw_pcm2 *v = p; int ml = 0, mr = 0;
		for (int i = 0; i < ZL_HW_PCM_FRAMES; i++) { int a = abs(v->s[2 * i]), b = abs(v->s[2 * i + 1]); if (a > ml) ml = a; if (b > mr) mr = b; }
		return snprintf(out, cap, "48 frames stereo, peak L %d R %d", ml, mr);
	}
	case ZL_FMT_GPIO: {
		const struct zl_hw_gpio *g = p;
		return snprintf(out, cap, "value %u  %s  seqno %u%s", g->value, g->edge == ZL_GPIO_RISING ? "rising " : g->edge == ZL_GPIO_FALLING ? "falling" : "halat  ",
		                g->line_seqno, g->dropped ? "  (events chhoote)" : "");
	}
	case ZL_FMT_ORIENT: {
		const struct zl_hw_orient *o = p; const double d = 57.29577951308232;
		return snprintf(out, cap, "roll %+7.2f  pitch %+7.2f  yaw %+8.2f deg  q (%.3f %.3f %.3f %.3f)%s", o->roll * d, o->pitch * d,
		                o->yaw * d, o->qw, o->qx, o->qy, o->qz, (o->flags & ZL_ORIENT_SETTLING) ? "  (settle ho raha)" : "");
	}
	case ZL_FMT_GPS: { const struct zl_hw_gps *v = p; return snprintf(out, cap, "lat %.6f lon %.6f alt %.1f fix %u sats %u", v->lat, v->lon, v->alt, v->fix, v->sats); }
	}
	return snprintf(out, cap, "(anjaan format %d)", fmt);
}
