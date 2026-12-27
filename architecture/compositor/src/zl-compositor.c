/* zl-compositor v0.4: ZeroLag OS ka display + input program (Layer 6).
 *
 * - DRM/KMS atomic, double buffer, har frame ka kernel flip time (kms.c)
 * - evdev touch/mouse, kernel timestamp CLOCK_MONOTONIC mein (input.c)
 * - frame scheduler: vblank se "margin" pehle jaag ke taaza input padhna (frame-scheduler.c)
 * - damage tracking: sirf badle hisse dobara (restore list har scanout buffer ki)
 * - --server: zl-display protocol, apps apni surface + buffer dete hain (display-server.c)
 *
 * Chalana:  zl-compositor [--frames N] [--hold SEC] [--card /dev/dri/card0] [--no-input]
 *                         [--margin-us US] [--rt-prio P] [--cpu N] [--server] [--socket PATH]
 *   --margin-us: vblank se kitna pehle frame banana (default 5000; 0 = flip ke turant baad)
 *   --rt-prio:   SCHED_FIFO priority (1-99), 0 = normal scheduling (default)
 *   --cpu:       is CPU pe pin karo (jaise RT core)
 *   --server:    apps ke liye socket kholo; compositor ki apni test window nahi banti
 *   --splash F:  boot logo (P6 PPM file), kaale background ke beech mein, pehle hi frame se
 * Output: har 60 frame pe ek line, aakhir mein flip summary + "ZL-COMP-OK", input aaya ho to
 *         "ZL-INPUT-OK", aur app ne touch ka jawab diya ho to app latency + "ZL-DISPLAY-OK".
 */
#define _GNU_SOURCE
#include "display-server.h"
#include "frame-scheduler.h"
#include "input.h"
#include "kms.h"

#include <errno.h>
#include <poll.h>
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

/* ---------- chhote drawing helpers (zl_image pe) ---------- */

static void fill(struct zl_image *im, int x, int y, int rw, int rh, uint32_t c)
{
	if (x < 0) { rw += x; x = 0; }
	if (y < 0) { rh += y; y = 0; }
	if (x + rw > (int)im->w) rw = (int)im->w - x;
	if (y + rh > (int)im->h) rh = (int)im->h - y;
	if (rw <= 0 || rh <= 0) return;
	for (int j = 0; j < rh; j++) {
		uint32_t *row = im->px + (uint64_t)(y + j) * im->stride + x;
		for (int i = 0; i < rw; i++) row[i] = c;
	}
}

static void circle(struct zl_image *im, int cx, int cy, int r, uint32_t c)
{
	for (int dy = -r; dy <= r; dy++) {
		int y = cy + dy;
		if (y < 0 || y >= (int)im->h) continue;
		for (int dx = -r; dx <= r; dx++) {
			int x = cx + dx;
			if (x < 0 || x >= (int)im->w || dx * dx + dy * dy > r * r) continue;
			im->px[(uint64_t)y * im->stride + x] = c;
		}
	}
}

static struct zl_image as_image(struct zl_kms *k, int bi)
{
	return (struct zl_image){ k->buf[bi].px, k->w, k->h, k->buf[bi].pitch / 4 };
}

/* ---------- damage tracking ----------
 * "scene" = jo screen pe hona chahiye (background + apps, ya test window). Har scanout buffer
 * ki ek restore list: scene ke wo hisse jo us buffer mein abhi purane hain. Frame banate waqt
 * pehle ye hisse scene se copy, phir upar ka overlay (pointer, patti), aur overlay ki jagah bhi
 * us buffer ki list mein (agli baar mitane ke liye). */
struct zl_rect { int x, y, w, h; };
#define MAX_DAMAGE 256
static struct zl_rect damage[ZL_NBUF][MAX_DAMAGE];
static int ndamage[ZL_NBUF], damage_full[ZL_NBUF];

static void mark(int bi, int x, int y, int w, int h)
{
	if (ndamage[bi] < MAX_DAMAGE) damage[bi][ndamage[bi]++] = (struct zl_rect){ x, y, w, h };
	else damage_full[bi] = 1;                   /* list bhar gayi: poori screen */
}

static void scene_damaged(void *ctx, int x, int y, int w, int h)
{
	(void)ctx;
	for (int bi = 0; bi < ZL_NBUF; bi++) mark(bi, x, y, w, h);
}

static void restore(struct zl_kms *k, int bi, const struct zl_image *scene)
{
	struct zl_image b = as_image(k, bi);
	if (damage_full[bi]) { ndamage[bi] = 1; damage[bi][0] = (struct zl_rect){ 0, 0, (int)k->w, (int)k->h }; }
	for (int r = 0; r < ndamage[bi]; r++) {
		struct zl_rect d = damage[bi][r];
		if (d.x < 0) { d.w += d.x; d.x = 0; }
		if (d.y < 0) { d.h += d.y; d.y = 0; }
		if (d.x + d.w > (int)k->w) d.w = (int)k->w - d.x;
		if (d.y + d.h > (int)k->h) d.h = (int)k->h - d.y;
		for (int j = 0; j < d.h; j++)
			memcpy(b.px + (uint64_t)(d.y + j) * b.stride + d.x,
			       scene->px + (uint64_t)(d.y + j) * scene->stride + d.x, (size_t)d.w * 4);
	}
	ndamage[bi] = 0; damage_full[bi] = 0;
}

/* ---------- scene aur overlay ---------- */

static void draw_background(struct zl_image *im)
{
	for (uint32_t y = 0; y < im->h; y++) {             /* upar se neeche halka gradient */
		uint32_t v = 0x10 + (y * 0x30) / im->h;
		uint32_t c = (v / 3) << 16 | (v / 2) << 8 | v;
		uint32_t *row = im->px + (uint64_t)y * im->stride;
		for (uint32_t x = 0; x < im->w; x++) row[x] = c;
	}
}

/* Boot splash: P6 PPM (sabse seedha image format: "P6 w h 255" + RGB bytes) padh ke
 * kaale background ke theek beech mein. Kernel ke baad screen kaali rehti hai, aur
 * compositor ka pehla hi frame ye logo hai, beech mein koi aur tasveer nahi. */
static int draw_splash(struct zl_image *im, const char *path)
{
	FILE *f = fopen(path, "rb");
	if (!f) { perror("zl-compositor: splash"); return -1; }
	int w = 0, h = 0, max = 0;
	if (fscanf(f, "P6 %d %d %d", &w, &h, &max) != 3 || w <= 0 || h <= 0 || w > 4096 || h > 4096 || max != 255 ||
	    fgetc(f) == EOF) {
		fprintf(stderr, "zl-compositor: %s sahi P6 PPM nahi\n", path); fclose(f); return -1;
	}
	unsigned char *rgb = malloc((size_t)w * h * 3);
	if (!rgb || fread(rgb, 3, (size_t)w * h, f) != (size_t)w * h) {
		fprintf(stderr, "zl-compositor: %s adhoora\n", path); free(rgb); fclose(f); return -1;
	}
	fclose(f);
	for (uint32_t y = 0; y < im->h; y++) memset(im->px + (uint64_t)y * im->stride, 0, (size_t)im->w * 4);
	int x0 = ((int)im->w - w) / 2, y0 = ((int)im->h - h) / 2;
	for (int y = 0; y < h; y++)
		for (int x = 0; x < w; x++) {
			int sx = x0 + x, sy = y0 + y;
			if (sx < 0 || sy < 0 || sx >= (int)im->w || sy >= (int)im->h) continue;
			const unsigned char *p = rgb + ((size_t)y * w + x) * 3;
			im->px[(uint64_t)sy * im->stride + sx] = (uint32_t)p[0] << 16 | (uint32_t)p[1] << 8 | p[2];
		}
	free(rgb);
	printf("zl-compositor: splash %dx%d (%s)\n", w, h, path);
	return 0;
}

/* Compositor ki apni test window (jab --server nahi). */
static void draw_test_window(struct zl_image *im)
{
	int w = (int)im->w, h = (int)im->h, ww = w * 3 / 5, wh = h * 3 / 5;
	int wx = (w - ww) / 2, wy = (h - wh) / 2;
	fill(im, wx + 8, wy + 8, ww, wh, 0x000a0f1a);       /* parchhai */
	fill(im, wx, wy, ww, wh, 0x00eef1f5);               /* window body */
	fill(im, wx, wy, ww, 36, 0x002b6cb0);               /* title bar */
	fill(im, wx + ww - 28, wy + 10, 16, 16, 0x00e53e3e);   /* close button */
}

/* Test window ki patti jo har frame aage badhti hai (dikhe ki frames chal rahe hain). */
static void draw_bar(struct zl_image *im, int bi, unsigned frame)
{
	int w = (int)im->w, h = (int)im->h, ww = w * 3 / 5, wh = h * 3 / 5;
	int wx = (w - ww) / 2, wy = (h - wh) / 2;
	int bar = 40, track = ww - 40 - bar;
	int pos = (int)(frame * 4 % (unsigned)(2 * track));
	if (pos > track) pos = 2 * track - pos;
	fill(im, wx + 20, wy + wh / 2 - 10, ww - 40, 20, 0x00cbd5e0);
	fill(im, wx + 20 + pos, wy + wh / 2 - 10, bar, 20, 0x0038a169);
	mark(bi, wx + 20, wy + wh / 2 - 10, ww - 40, 20);
}

#define TRAIL 32
static int trail_x[TRAIL], trail_y[TRAIL], trail_n, trail_i;

/* Pointer: pichhli jagahon ki halki lakeer, aur abhi wali jagah pe bada dot
 * (dabaya hua = laal, sirf hover = narangi). */
static void draw_pointer(struct zl_image *im, int bi, const struct zl_pointer *p)
{
	for (int i = 0; i < trail_n; i++) {
		int j = (trail_i - 1 - i + TRAIL) % TRAIL;
		circle(im, trail_x[j], trail_y[j], 5, 0x00a0aec0);
		mark(bi, trail_x[j] - 5, trail_y[j] - 5, 11, 11);
	}
	circle(im, p->x, p->y, 16, 0x00ffffff);
	circle(im, p->x, p->y, 13, p->down ? 0x00e53e3e : 0x00ed8936);
	mark(bi, p->x - 16, p->y - 16, 33, 33);
}

static int cmp_u64(const void *a, const void *b)
{
	uint64_t x = *(const uint64_t *)a, y = *(const uint64_t *)b;
	return x < y ? -1 : x > y;
}

static void print_lat(const char *what, uint64_t *v, unsigned n)
{
	qsort(v, n, sizeof *v, cmp_u64);
	printf("%s p50 %.3f ms, p99 %.3f ms, max %.3f ms (%u samples)\n", what,
	       v[n / 2] / 1e6, v[(n * 99) / 100] / 1e6, v[n - 1] / 1e6, n);
}

static void forward_input(void *ctx, const struct zl_pointer *p)
{
	zl_server_input(ctx, p);
}

int main(int argc, char **argv)
{
	unsigned frames = 300; int hold = 0, use_input = 1, rt_prio = 0, cpu = -1, serve = 0;
	long margin_us = 5000; const char *card = NULL, *sock = NULL, *splash = NULL;
	for (int i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "--frames") && i + 1 < argc) frames = (unsigned)atoi(argv[++i]);
		else if (!strcmp(argv[i], "--hold") && i + 1 < argc) hold = atoi(argv[++i]);
		else if (!strcmp(argv[i], "--card") && i + 1 < argc) card = argv[++i];
		else if (!strcmp(argv[i], "--no-input")) use_input = 0;
		else if (!strcmp(argv[i], "--margin-us") && i + 1 < argc) margin_us = atol(argv[++i]);
		else if (!strcmp(argv[i], "--rt-prio") && i + 1 < argc) rt_prio = atoi(argv[++i]);
		else if (!strcmp(argv[i], "--cpu") && i + 1 < argc) cpu = atoi(argv[++i]);
		else if (!strcmp(argv[i], "--server")) serve = 1;
		else if (!strcmp(argv[i], "--socket") && i + 1 < argc) { sock = argv[++i]; serve = 1; }
		else if (!strcmp(argv[i], "--splash") && i + 1 < argc) splash = argv[++i];
		else {
			fprintf(stderr, "use: %s [--frames N] [--hold SEC] [--card PATH] [--no-input] "
			                "[--margin-us US] [--rt-prio P] [--cpu N] [--server] [--socket PATH] [--splash FILE.ppm]\n", argv[0]);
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
		/* Sirf abhi ki memory lock. MCL_FUTURE nahi: tab har naye app buffer ka mmap poora lock hota
		 * (QEMU mein ~130 ms ki rukawat dekhi). App buffers ka setup baad mein alag thread pe jayega. */
		if (mlockall(MCL_CURRENT)) perror("zl-compositor: mlockall");
	}

	struct zl_kms k;
	if (zl_kms_open(&k, card)) return 1;
	printf("zl-compositor: display %ux%u @ %u.%03u Hz, crtc %u, plane %u\n",
	       k.w, k.h, k.refresh_mhz / 1000, k.refresh_mhz % 1000, k.crtc_id, k.plane_id);
	uint64_t period = k.refresh_mhz ? 1000000000000ull / k.refresh_mhz : 16666667ull;

	/* base = background (+ test window), scene = base + apps. */
	struct zl_image base = { malloc((size_t)k.w * k.h * 4), k.w, k.h, k.w };
	struct zl_image scene = { malloc((size_t)k.w * k.h * 4), k.w, k.h, k.w };
	uint64_t *lat = calloc(frames + 1, sizeof *lat), *app_lat = calloc(4 * (frames + 1), sizeof *app_lat);
	if (!base.px || !scene.px || !lat || !app_lat) { fprintf(stderr, "zl-compositor: memory\n"); return 1; }
	if (!splash || draw_splash(&base, splash)) {
		draw_background(&base);
		if (!serve) draw_test_window(&base);
	}
	memcpy(scene.px, base.px, (size_t)k.w * k.h * 4);
	for (int bi = 0; bi < ZL_NBUF; bi++) mark(bi, 0, 0, (int)k.w, (int)k.h);

	struct zl_server srv; int have_srv = 0;
	if (serve) {
		if (zl_server_open(&srv, sock, &scene, &base, period, scene_damaged, NULL)) return 1;
		have_srv = 1;
	}

	struct zl_input in = {0};
	if (use_input && zl_input_open(&in, k.w, k.h) == 0)
		printf("zl-input: koi mouse/touch device nahi mila, sirf display chalega\n");
	if (have_srv) { in.on_report = forward_input; in.on_report_ctx = &srv; }

	struct zl_frame_sched fs;
	zl_frame_sched_init(&fs, period, (uint64_t)margin_us * 1000ull);
	printf("frame-scheduler: margin %.3f ms%s, rt-prio %d, cpu %d\n", fs.margin_ns / 1e6,
	       fs.margin_ns ? "" : " (band: flip ke turant baad frame)", rt_prio, cpu);

	/* Pehla frame: modeset. */
	struct zl_image b0 = as_image(&k, 0);
	restore(&k, 0, &scene);
	if (!serve && !splash) draw_bar(&b0, 0, 0);
	if (zl_kms_modeset(&k, 0)) { zl_kms_close(&k); return 1; }

	uint64_t prev = 0, first = 0, sum = 0, maxd = 0, mind = ~0ull, max_render = 0;
	unsigned missed = 0, n = 0, nlat = 0, napp = 0, deadline_miss = 0, f = 0;
	int back = 1, waiting_flip = 0, failed = 0;
	uint64_t wake = 0, cur_in_ts = 0;

	/* Ek hi event loop: flip event, touch, apps ke messages, aur frame ka waqt. */
	while (f < frames && !failed) {
		struct pollfd pfd[2 + ZL_INPUT_MAX_DEV + 1 + ZL_SRV_MAX_CLIENTS];
		int np = 0, in0, srv0;
		if (waiting_flip) pfd[np++] = (struct pollfd){ .fd = k.fd, .events = POLLIN };
		in0 = np;
		for (int i = 0; i < in.ndev; i++) pfd[np++] = (struct pollfd){ .fd = zl_input_fd(&in, i), .events = POLLIN };
		srv0 = np;
		if (have_srv) np += zl_server_pollfds(&srv, pfd + np, (int)(sizeof pfd / sizeof pfd[0]) - np);

		struct timespec to;
		uint64_t now = zl_now_ns();
		if (waiting_flip) to = (struct timespec){ 1, 0 };                         /* flip ka watchdog */
		else if (wake > now) to = (struct timespec){ (time_t)((wake - now) / 1000000000ull), (long)((wake - now) % 1000000000ull) };
		else to = (struct timespec){ 0, 0 };                                       /* frame ka waqt ho gaya */
		int r = ppoll(pfd, (nfds_t)np, &to, NULL);
		if (r < 0 && errno != EINTR) { perror("zl-compositor: ppoll"); break; }
		if (r == 0 && waiting_flip) { fprintf(stderr, "zl-compositor: 1 second tak flip nahi aaya\n"); break; }

		for (int i = in0; i < srv0; i++) if (pfd[i].revents) { zl_input_read(&in); break; }
		if (have_srv) zl_server_handle(&srv, pfd + srv0, np - srv0);

		if (waiting_flip && pfd[0].revents) {
			uint64_t ts; uint32_t seq;
			if (zl_kms_wait_flip(&k, &ts, &seq)) { failed = 1; break; }
			waiting_flip = 0; f++;
			if (fs.target_vblank_ns && ts > fs.target_vblank_ns + period / 2) deadline_miss++;
			zl_frame_sched_flipped(&fs, ts);
			if (cur_in_ts && ts > cur_in_ts) lat[nlat++] = ts - cur_in_ts;   /* touch -> flip (compositor dot) */
			if (have_srv) napp += (unsigned)zl_server_flipped(&srv, ts, seq, app_lat + napp, (int)(4 * (frames + 1) - napp));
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
			wake = zl_frame_sched_wake_time(&fs);
			continue;
		}
		if (waiting_flip || zl_now_ns() < wake) continue;

		/* Frame ka waqt: sabse taaza input lo, badle hisse banao, commit. */
		zl_frame_sched_woke(&fs, wake);
		uint64_t t0 = zl_now_ns();
		if (in.ndev) zl_input_read(&in);
		cur_in_ts = 0;
		/* Compositor ka apna pointer tabhi jab koi app screen pe nahi (app khud apna touch dikhata hai). */
		int show_ptr = in.ndev && !(have_srv && zl_server_has_surfaces(&srv));
		if (in.ptr.moved) {
			if (show_ptr) cur_in_ts = in.ptr.ts_ns;
			in.ptr.moved = 0;
			trail_x[trail_i] = in.ptr.x; trail_y[trail_i] = in.ptr.y;
			trail_i = (trail_i + 1) % TRAIL; if (trail_n < TRAIL) trail_n++;
		}
		if (have_srv) zl_server_frame_begin(&srv);
		struct zl_image bb = as_image(&k, back);
		restore(&k, back, &scene);
		if (!serve && !splash) draw_bar(&bb, back, f + 1);
		if (show_ptr) draw_pointer(&bb, back, &in.ptr);
		uint64_t render = zl_now_ns() - t0;
		if (render > max_render) max_render = render;
		if (zl_kms_flip(&k, back)) { failed = 1; break; }
		waiting_flip = 1;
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
		printf("input: %u SYN_REPORT, aakhri jagah %d,%d %s\n", in.ptr.reports, in.ptr.x, in.ptr.y, in.ptr.down ? "(daba hua)" : "");
		print_lat("input: touch->flip (compositor ka dot)", lat, nlat);
		printf("ZL-INPUT-OK\n");
	}
	if (have_srv) {
		printf("zl-display: %u apps aaye, %u commits\n", srv.clients_seen, srv.commits);
		if (napp) { print_lat("zl-display: touch->app->flip", app_lat, napp); printf("ZL-DISPLAY-OK\n"); }
	}
	fflush(stdout);
	if (hold > 0) sleep((unsigned)hold);   /* aakhri frame screen pe rehne do (screenshot ke liye) */
	if (have_srv) zl_server_close(&srv);
	zl_input_close(&in);
	free(lat); free(app_lat); free(base.px); free(scene.px);
	zl_kms_close(&k);
	return n + 1 == frames ? 0 : 1;
}
