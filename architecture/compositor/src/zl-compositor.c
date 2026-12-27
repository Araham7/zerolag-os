/* zl-compositor v0.2: screen pe background + ek window, double buffer, har frame ka flip time,
 * aur mouse/touch (evdev) jahan ho wahan ek dot. Har input ka "touch se flip" time naapta hai.
 *
 * Abhi ye Layer 6 ke step 2 aur 3 hain (docs/architecture.md): apps aur protocol baad mein.
 * Chalana:  zl-compositor [--frames N] [--hold SEC] [--card /dev/dri/card0] [--no-input]
 * Output: har 60 frame pe ek line, aakhir mein flip summary + "ZL-COMP-OK",
 *         aur input aaya ho to latency summary + "ZL-INPUT-OK".
 */
#define _GNU_SOURCE
#include "input.h"
#include "kms.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static void fill(struct zl_buf *b, uint32_t w, uint32_t h, int x, int y, int rw, int rh, uint32_t c)
{
	if (x < 0) { rw += x; x = 0; }
	if (y < 0) { rh += y; y = 0; }
	if (x + rw > (int)w) rw = (int)w - x;
	if (y + rh > (int)h) rh = (int)h - y;
	if (rw <= 0 || rh <= 0) return;
	uint32_t stride = b->pitch / 4;
	for (int j = 0; j < rh; j++) {
		uint32_t *row = b->px + (uint64_t)(y + j) * stride + x;
		for (int i = 0; i < rw; i++) row[i] = c;
	}
}

static void circle(struct zl_buf *b, uint32_t w, uint32_t h, int cx, int cy, int r, uint32_t c)
{
	uint32_t stride = b->pitch / 4;
	for (int dy = -r; dy <= r; dy++) {
		int y = cy + dy;
		if (y < 0 || y >= (int)h) continue;
		for (int dx = -r; dx <= r; dx++) {
			int x = cx + dx;
			if (x < 0 || x >= (int)w || dx * dx + dy * dy > r * r) continue;
			b->px[(uint64_t)y * stride + x] = c;
		}
	}
}

#define TRAIL 32
static int trail_x[TRAIL], trail_y[TRAIL], trail_n, trail_i;

/* Pointer: pichhli jagahon ki halki lakeer, aur abhi wali jagah pe bada dot
 * (dabaya hua = laal, sirf hover = narangi). */
static void draw_pointer(struct zl_kms *k, struct zl_buf *b, const struct zl_pointer *p)
{
	for (int i = 0; i < trail_n; i++) {
		int j = (trail_i - 1 - i + TRAIL) % TRAIL;
		circle(b, k->w, k->h, trail_x[j], trail_y[j], 5, 0x00a0aec0);
	}
	circle(b, k->w, k->h, p->x, p->y, 16, 0x00ffffff);
	circle(b, k->w, k->h, p->x, p->y, 13, p->down ? 0x00e53e3e : 0x00ed8936);
}

static int cmp_u64(const void *a, const void *b)
{
	uint64_t x = *(const uint64_t *)a, y = *(const uint64_t *)b;
	return x < y ? -1 : x > y;
}

/* Ek frame: gehra neela background, beech mein ek window (title bar + body),
 * aur body mein ek patti jo har frame thodi aage badhti hai (taaki dikhe ki frames chal rahe hain). */
static void draw(struct zl_kms *k, struct zl_buf *b, unsigned frame)
{
	uint32_t w = k->w, h = k->h, stride = b->pitch / 4;
	for (uint32_t y = 0; y < h; y++) {                 /* upar se neeche halka gradient */
		uint32_t v = 0x10 + (y * 0x30) / h;
		uint32_t c = (v / 3) << 16 | (v / 2) << 8 | v;
		uint32_t *row = b->px + (uint64_t)y * stride;
		for (uint32_t x = 0; x < w; x++) row[x] = c;
	}
	int ww = (int)w * 3 / 5, wh = (int)h * 3 / 5;
	int wx = ((int)w - ww) / 2, wy = ((int)h - wh) / 2;
	fill(b, w, h, wx + 8, wy + 8, ww, wh, 0x000a0f1a);   /* parchhai */
	fill(b, w, h, wx, wy, ww, wh, 0x00eef1f5);           /* window body */
	fill(b, w, h, wx, wy, ww, 36, 0x002b6cb0);           /* title bar */
	fill(b, w, h, wx + ww - 28, wy + 10, 16, 16, 0x00e53e3e);   /* close button */
	int bar = 40, track = ww - 40 - bar;
	int pos = (int)(frame * 4 % (unsigned)(2 * track));
	if (pos > track) pos = 2 * track - pos;
	fill(b, w, h, wx + 20, wy + wh / 2 - 10, ww - 40, 20, 0x00cbd5e0);
	fill(b, w, h, wx + 20 + pos, wy + wh / 2 - 10, bar, 20, 0x0038a169);
}

int main(int argc, char **argv)
{
	unsigned frames = 300; int hold = 0, use_input = 1; const char *card = NULL;
	for (int i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "--frames") && i + 1 < argc) frames = (unsigned)atoi(argv[++i]);
		else if (!strcmp(argv[i], "--hold") && i + 1 < argc) hold = atoi(argv[++i]);
		else if (!strcmp(argv[i], "--card") && i + 1 < argc) card = argv[++i];
		else if (!strcmp(argv[i], "--no-input")) use_input = 0;
		else { fprintf(stderr, "use: %s [--frames N] [--hold SEC] [--card PATH] [--no-input]\n", argv[0]); return 2; }
	}

	struct zl_kms k;
	if (zl_kms_open(&k, card)) return 1;
	printf("zl-compositor: display %ux%u @ %u.%03u Hz, crtc %u, plane %u\n",
	       k.w, k.h, k.refresh_mhz / 1000, k.refresh_mhz % 1000, k.crtc_id, k.plane_id);

	struct zl_input in = {0};
	if (use_input && zl_input_open(&in, k.w, k.h) == 0)
		printf("zl-input: koi mouse/touch device nahi mila, sirf display chalega\n");
	uint64_t *lat = calloc(frames + 1, sizeof *lat);
	unsigned nlat = 0;
	if (!lat) { zl_kms_close(&k); return 1; }

	draw(&k, &k.buf[0], 0);
	if (zl_kms_modeset(&k, 0)) { zl_kms_close(&k); return 1; }

	uint64_t period = k.refresh_mhz ? 1000000000000ull / k.refresh_mhz : 16666667ull;
	uint64_t prev = 0, first = 0, sum = 0, maxd = 0, mind = ~0ull; unsigned missed = 0, n = 0;
	int back = 1;
	for (unsigned f = 1; f <= frames; f++) {
		/* Frame banane se theek pehle jo input aaya hai wo padho (abhi frame scheduler
		 * nahi hai: ye "vblank ke turant baad padho" wala sabse seedha tareeka hai). */
		uint64_t in_ts = 0;
		if (in.ndev) {
			zl_input_read(&in);
			if (in.ptr.moved) {
				in_ts = in.ptr.ts_ns; in.ptr.moved = 0;
				trail_x[trail_i] = in.ptr.x; trail_y[trail_i] = in.ptr.y;
				trail_i = (trail_i + 1) % TRAIL; if (trail_n < TRAIL) trail_n++;
			}
		}
		draw(&k, &k.buf[back], f);
		if (in.ndev) draw_pointer(&k, &k.buf[back], &in.ptr);
		if (zl_kms_flip(&k, back)) break;
		uint64_t ts; uint32_t seq;
		if (zl_kms_wait_flip(&k, &ts, &seq)) break;
		if (in_ts && ts > in_ts) lat[nlat++] = ts - in_ts;   /* touch se flip tak */
		if (prev) {
			uint64_t d = ts - prev;
			sum += d; n++;
			if (d > maxd) maxd = d;
			if (d < mind) mind = d;
			if (d > period * 3 / 2) missed++;
		} else first = ts;
		prev = ts;
		if (f % 60 == 0)
			printf("frame %u: ts_flip %llu.%06llu s\n", f,
			       (unsigned long long)(ts / 1000000000ull), (unsigned long long)(ts % 1000000000ull / 1000));
		back ^= 1;
	}
	if (n) {
		printf("summary: %u flips in %.3f s, avg %.3f ms, min %.3f ms, max %.3f ms, missed vblank %u (period %.3f ms)\n",
		       n + 1, (prev - first) / 1e9, sum / 1e6 / n, mind / 1e6, maxd / 1e6, missed, period / 1e6);
		if (n + 1 == frames) printf("ZL-COMP-OK\n");
	}
	if (nlat) {
		qsort(lat, nlat, sizeof *lat, cmp_u64);
		printf("input: %u SYN_REPORT, %u frames mein naya input dikha; touch->flip p50 %.3f ms, p99 %.3f ms, max %.3f ms\n",
		       in.ptr.reports, nlat, lat[nlat / 2] / 1e6, lat[(nlat * 99) / 100] / 1e6, lat[nlat - 1] / 1e6);
		printf("input: aakhri jagah %d,%d %s\n", in.ptr.x, in.ptr.y, in.ptr.down ? "(daba hua)" : "");
		printf("ZL-INPUT-OK\n");
	}
	fflush(stdout);
	if (hold > 0) sleep((unsigned)hold);   /* aakhri frame screen pe rehne do (screenshot ke liye) */
	zl_input_close(&in);
	free(lat);
	zl_kms_close(&k);
	return n + 1 == frames ? 0 : 1;
}
