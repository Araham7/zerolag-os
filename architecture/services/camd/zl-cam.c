/* zl-cam: camera ki halat, frame ki photo (PPM), aur naap (fps, latency).
 *   zl-cam                       halat (/run/zl/camera)
 *   zl-cam grab out.ppm [N]      N-va frame (default 10) PPM mein (YUYV -> RGB)
 *   zl-cam bench [frames]        fps aur latency (frame poora -> app ke haath)  */
#define _GNU_SOURCE
#include "zl_cam.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static uint64_t now_ns(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1000000000ull + t.tv_nsec; }
static int cmpu(const void *a, const void *b) { uint64_t x = *(const uint64_t *)a, y = *(const uint64_t *)b; return x < y ? -1 : x > y; }
static uint8_t clip(int v) { return v < 0 ? 0 : v > 255 ? 255 : v; }

int zl_cam_yuyv_to_ppm(const char *path, const uint8_t *p, uint32_t w, uint32_t h, uint32_t stride)
{
	FILE *f = fopen(path, "wb"); if (!f) return -errno;
	fprintf(f, "P6\n%u %u\n255\n", w, h);
	uint8_t *row = malloc(w * 3);
	for (uint32_t y = 0; y < h; y++) {
		const uint8_t *s = p + y * stride;
		for (uint32_t x = 0; x + 1 < w; x += 2, s += 4) {
			int u = s[1] - 128, v = s[3] - 128;
			for (int k = 0; k < 2; k++) {
				int c = (s[k * 2] - 16) * 298;
				uint8_t *o = row + (x + k) * 3;
				o[0] = clip((c + 409 * v + 128) >> 8);
				o[1] = clip((c - 100 * u - 208 * v + 128) >> 8);
				o[2] = clip((c + 516 * u + 128) >> 8);
			}
		}
		fwrite(row, 1, w * 3, f);
	}
	free(row); fclose(f);
	return 0;
}

int main(int argc, char **argv)
{
	const char *sock = getenv("ZL_CAM_SOCK") ? getenv("ZL_CAM_SOCK") : ZL_CAM_SOCK;
	if (argc < 2) {
		FILE *f = fopen(getenv("ZL_CAM_STATUS") ? getenv("ZL_CAM_STATUS") : ZL_CAM_STATUS, "r");
		if (!f) { fprintf(stderr, "zl-cam: zl-camd nahi chal raha\n"); return 1; }
		char l[256]; while (fgets(l, sizeof l, f)) fputs(l, stdout); fclose(f); return 0;
	}
	struct zl_cam *c; int e = zl_cam_open(sock, &c);
	if (e) { fprintf(stderr, "zl-cam: camera nahi khula: %s\n", strerror(-e)); return 1; }
	const struct zl_cam_hello *h = zl_cam_info(c);
	if (!strcmp(argv[1], "grab") && argc >= 3) {
		int want = argc > 3 ? atoi(argv[3]) : 10;
		struct zl_cam_frame f;
		for (int i = 0; i < want; i++) {
			if (zl_cam_next(c, &f, 2000) != 1) { fprintf(stderr, "zl-cam: frame nahi aaya\n"); return 1; }
			if (i + 1 < want) zl_cam_release(c, &f);
		}
		if (h->fourcc != (uint32_t)('Y' | 'U' << 8 | 'Y' << 16 | (uint32_t)'V' << 24)) { fprintf(stderr, "zl-cam: sirf YUYV ki photo\n"); return 1; }
		e = zl_cam_yuyv_to_ppm(argv[2], f.data, h->width, h->height, h->stride);
		printf("frame seq %llu (%ux%u) -> %s\n", (unsigned long long)f.seq, h->width, h->height, argv[2]);
		zl_cam_release(c, &f);
	} else if (!strcmp(argv[1], "bench")) {
		int n = argc > 2 ? atoi(argv[2]) : 120; if (n < 2) n = 2;
		uint64_t *lat = calloc(n, sizeof *lat), t0 = 0, s0 = 0, s1 = 0; int got = 0;   /* zl-camd ne liya -> app */
		struct zl_cam_frame f;
		while (got < n && zl_cam_next(c, &f, 2000) == 1) {
			uint64_t t = now_ns(); lat[got] = t - f.dq_ns;
			if (!got) { t0 = t; s0 = f.seq; } s1 = f.seq;
			zl_cam_release(c, &f); got++;
		}
		double secs = (now_ns() - t0) / 1e9;
		qsort(lat, got, sizeof *lat, cmpu);
		printf("%d frames %.1f fps (seq %llu..%llu, gaye %llu), zl-camd -> app p50 %.0f us p99 %.0f us max %.0f us\n", got,
		       (got - 1) / secs, (unsigned long long)s0, (unsigned long long)s1, (unsigned long long)(s1 - s0 + 1 - got),
		       lat[got / 2] / 1e3, lat[got * 99 / 100] / 1e3, lat[got - 1] / 1e3);
		free(lat);
	} else { fprintf(stderr, "zl-cam [grab out.ppm [N] | bench [N]]\n"); return 2; }
	zl_cam_close(c);
	return 0;
}
