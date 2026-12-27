/* zl-compositor v0.3: screen pe background + ek window, double buffer, har frame ka flip time,
 * mouse/touch (evdev) jahan ho wahan ek dot, aur frame scheduler: vblank se "margin" pehle
 * jaag ke sabse taaza input padhna. Har input ka "touch se flip" time naapta hai.
 *
 * Abhi ye Layer 6 ke step 2, 3 aur frame scheduler hain (docs/architecture.md): apps aur protocol baad mein.
 * Chalana:  zl-compositor [--frames N] [--hold SEC] [--card /dev/dri/card0] [--no-input]
 *                         [--margin-us US] [--rt-prio P] [--cpu N]
 *   --margin-us: vblank se kitna pehle frame banana (default 5000; 0 = flip ke turant baad, purana tareeka)
 *   --rt-prio:   SCHED_FIFO priority (1-99), 0 = normal scheduling (default)
 *   --cpu:       is CPU pe pin karo (jaise RT core)
 * Output: har 60 frame pe ek line, aakhir mein flip summary + "ZL-COMP-OK",
 *         aur input aaya ho to latency summary + "ZL-INPUT-OK".
 */
#define _GNU_SOURCE
#include "frame-scheduler.h"
#include "input.h"
#include "kms.h"

#include <sched.h>
#include <stdio.h>
#include <sys/mman.h>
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

/* Damage tracking: poori screen har frame dobara nahi banti. Ek "base" tasveer
 * (background + window) ek baar banti hai; har buffer ke liye yaad rakhte hain ki
 * pichhli baar usme kahan kya banaya tha, aur agli baar sirf wahi hisse base se
 * wapas copy karte hain. Isse frame banane ka time poori screen se ghat ke kuch
 * chhote dabbon jitna reh jata hai. */
struct zl_rect { int x, y, w, h; };
#define MAX_DAMAGE (TRAIL + 4)
static struct zl_rect damage[ZL_NBUF][MAX_DAMAGE];
static int ndamage[ZL_NBUF];
static int trail_x[TRAIL], trail_y[TRAIL], trail_n, trail_i;

static void mark(int bi, int x, int y, int w, int h)
{
	if (ndamage[bi] < MAX_DAMAGE) damage[bi][ndamage[bi]++] = (struct zl_rect){ x, y, w, h };
}

/* Buffer bi ke pichhle damage hisse base se wapas copy karo. */
static void restore(struct zl_kms *k, int bi, const struct zl_buf *base)
{
	struct zl_buf *b = &k->buf[bi];
	for (int r = 0; r < ndamage[bi]; r++) {
		struct zl_rect d = damage[bi][r];
		if (d.x < 0) { d.w += d.x; d.x = 0; }
		if (d.y < 0) { d.h += d.y; d.y = 0; }
		if (d.x + d.w > (int)k->w) d.w = (int)k->w - d.x;
		if (d.y + d.h > (int)k->h) d.h = (int)k->h - d.y;
		for (int j = 0; j < d.h; j++)
			memcpy(b->px + (uint64_t)(d.y + j) * (b->pitch / 4) + d.x,
			       base->px + (uint64_t)(d.y + j) * (base->pitch / 4) + d.x, (size_t)d.w * 4);
	}
	ndamage[bi] = 0;
}

/* Pointer: pichhli jagahon ki halki lakeer, aur abhi wali jagah pe bada dot
 * (dabaya hua = laal, sirf hover = narangi). */
static void draw_pointer(struct zl_kms *k, int bi, const struct zl_pointer *p)
{
	struct zl_buf *b = &k->buf[bi];
	for (int i = 0; i < trail_n; i++) {
		int j = (trail_i - 1 - i + TRAIL) % TRAIL;
		circle(b, k->w, k->h, trail_x[j], trail_y[j], 5, 0x00a0aec0);
		mark(bi, trail_x[j] - 5, trail_y[j] - 5, 11, 11);
	}
	circle(b, k->w, k->h, p->x, p->y, 16, 0x00ffffff);
	circle(b, k->w, k->h, p->x, p->y, 13, p->down ? 0x00e53e3e : 0x00ed8936);
	mark(bi, p->x - 16, p->y - 16, 33, 33);
}

static int cmp_u64(const void *a, const void *b)
{
	uint64_t x = *(const uint64_t *)a, y = *(const uint64_t *)b;
	return x < y ? -1 : x > y;
}

/* Base tasveer (ek hi baar): gehra neela background, beech mein ek window (title bar + body). */
static void draw_scene(struct zl_kms *k, struct zl_buf *b)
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
}

/* Body mein ek patti jo har frame thodi aage badhti hai (taaki dikhe ki frames chal rahe hain).
 * Poori track har baar dobara banti hai, isliye iska damage alag se yaad nahi rakhna padta. */
static void draw_bar(struct zl_kms *k, struct zl_buf *b, unsigned frame)
{
	uint32_t w = k->w, h = k->h;
	int ww = (int)w * 3 / 5, wh = (int)h * 3 / 5;
	int wx = ((int)w - ww) / 2, wy = ((int)h - wh) / 2;
	int bar = 40, track = ww - 40 - bar;
	int pos = (int)(frame * 4 % (unsigned)(2 * track));
	if (pos > track) pos = 2 * track - pos;
	fill(b, w, h, wx + 20, wy + wh / 2 - 10, ww - 40, 20, 0x00cbd5e0);
	fill(b, w, h, wx + 20 + pos, wy + wh / 2 - 10, bar, 20, 0x0038a169);
}

int main(int argc, char **argv)
{
	unsigned frames = 300; int hold = 0, use_input = 1, rt_prio = 0, cpu = -1; const char *card = NULL;
	long margin_us = 5000;
	for (int i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "--frames") && i + 1 < argc) frames = (unsigned)atoi(argv[++i]);
		else if (!strcmp(argv[i], "--hold") && i + 1 < argc) hold = atoi(argv[++i]);
		else if (!strcmp(argv[i], "--card") && i + 1 < argc) card = argv[++i];
		else if (!strcmp(argv[i], "--no-input")) use_input = 0;
		else if (!strcmp(argv[i], "--margin-us") && i + 1 < argc) margin_us = atol(argv[++i]);
		else if (!strcmp(argv[i], "--rt-prio") && i + 1 < argc) rt_prio = atoi(argv[++i]);
		else if (!strcmp(argv[i], "--cpu") && i + 1 < argc) cpu = atoi(argv[++i]);
		else {
			fprintf(stderr, "use: %s [--frames N] [--hold SEC] [--card PATH] [--no-input] "
			                "[--margin-us US] [--rt-prio P] [--cpu N]\n", argv[0]);
			return 2;
		}
	}
	if (margin_us < 0) margin_us = 0;

	/* RT: CPU pin, SCHED_FIFO, aur saari memory lock (hot path pe page fault nahi). */
	if (cpu >= 0) {
		cpu_set_t set; CPU_ZERO(&set); CPU_SET(cpu, &set);
		if (sched_setaffinity(0, sizeof set, &set)) perror("zl-compositor: CPU pin");
	}
	if (rt_prio > 0) {
		struct sched_param sp = { .sched_priority = rt_prio };
		if (sched_setscheduler(0, SCHED_FIFO, &sp)) perror("zl-compositor: SCHED_FIFO");
		if (mlockall(MCL_CURRENT | MCL_FUTURE)) perror("zl-compositor: mlockall");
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

	/* Base tasveer ek baar banao aur dono buffers mein copy karo. */
	struct zl_buf base = { .pitch = k.w * 4 };
	base.px = malloc((size_t)base.pitch * k.h);
	if (!base.px) { zl_kms_close(&k); return 1; }
	draw_scene(&k, &base);
	for (int bi = 0; bi < ZL_NBUF; bi++)
		for (uint32_t y = 0; y < k.h; y++)
			memcpy(k.buf[bi].px + (uint64_t)y * (k.buf[bi].pitch / 4), base.px + (uint64_t)y * k.w, (size_t)k.w * 4);
	draw_bar(&k, &k.buf[0], 0);
	if (zl_kms_modeset(&k, 0)) { zl_kms_close(&k); return 1; }

	uint64_t period = k.refresh_mhz ? 1000000000000ull / k.refresh_mhz : 16666667ull;
	struct zl_frame_sched fs;
	zl_frame_sched_init(&fs, period, (uint64_t)margin_us * 1000ull);
	printf("frame-scheduler: margin %.3f ms%s, rt-prio %d, cpu %d\n", fs.margin_ns / 1e6,
	       fs.margin_ns ? "" : " (band: flip ke turant baad frame)", rt_prio, cpu);
	unsigned deadline_miss = 0; uint64_t max_render = 0;
	uint64_t prev = 0, first = 0, sum = 0, maxd = 0, mind = ~0ull; unsigned missed = 0, n = 0;
	int back = 1;
	for (unsigned f = 1; f <= frames; f++) {
		/* Frame banane se theek pehle jo input aaya hai wo padho (abhi frame scheduler
		 * nahi hai: ye "vblank ke turant baad padho" wala sabse seedha tareeka hai). */
		zl_frame_sched_wait(&fs);                    /* vblank - margin tak so jao */
		uint64_t t0 = zl_now_ns();
		uint64_t in_ts = 0;
		if (in.ndev) {
			zl_input_read(&in);
			if (in.ptr.moved) {
				in_ts = in.ptr.ts_ns; in.ptr.moved = 0;
				trail_x[trail_i] = in.ptr.x; trail_y[trail_i] = in.ptr.y;
				trail_i = (trail_i + 1) % TRAIL; if (trail_n < TRAIL) trail_n++;
			}
		}
		restore(&k, back, &base);                   /* sirf pichhle frame ke badle hisse */
		draw_bar(&k, &k.buf[back], f);
		if (in.ndev) draw_pointer(&k, back, &in.ptr);
		uint64_t render = zl_now_ns() - t0;
		if (render > max_render) max_render = render;
		if (zl_kms_flip(&k, back)) break;
		uint64_t ts; uint32_t seq;
		if (zl_kms_wait_flip(&k, &ts, &seq)) break;
		/* Jis vblank ke liye banaya tha, us se aadha period se zyada baad aaya = deadline chhoot gayi. */
		if (fs.target_vblank_ns && ts > fs.target_vblank_ns + period / 2) deadline_miss++;
		zl_frame_sched_flipped(&fs, ts);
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
		printf("frame-scheduler: render max %.3f ms, deadline miss %u, der se jaage %u, jaagne mein max der %.3f ms\n",
		       max_render / 1e6, deadline_miss, fs.late_wakeups, fs.max_wake_late_ns / 1e6);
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
	free(base.px);
	zl_kms_close(&k);
	return n + 1 == frames ? 0 : 1;
}
