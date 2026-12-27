/* zl-hw: Hardware Tree ka CLI. Har naya node isi se pehli baar test hota hai.
 *   zl-hw ls                          nodes, rate, readers (zl-hwd ki halat file se)
 *   zl-hw cat NODE                    ek taza sample
 *   zl-hw stream NODE [--rate HZ] [--secs S | --count N] [--quiet] [--cap]
 *                                     samples + aakhir mein rate, seq gap, jitter
 *   zl-hw set NODE 0|1               output GPIO line pe likho (zl-hwd ke set socket se)
 * --cap: pehle zl-capd se token maango (mic jaise sensitive nodes ke liye).
 * Env: ZL_HW_SOCK, ZL_HW_NODES, ZL_CAP_APP_SOCK.
 */
#define _GNU_SOURCE
#include "zl_hw.h"
#include "zl_ring_hot.h"
#include "zl_ring_ctl.h"
#include "zl_cap.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int cmp_u64(const void *a, const void *b) { uint64_t x = *(const uint64_t *)a, y = *(const uint64_t *)b; return x < y ? -1 : x > y; }

static int usage(void)
{
	fprintf(stderr, "zl-hw ls\nzl-hw cat NODE [--cap]\nzl-hw stream NODE [--rate HZ] [--secs S | --count N] [--quiet] [--cap]\n"
	                "zl-hw record NODE [--rate HZ] [--secs S | --count N] [--cap] > file   (CSV t_ms,values; PCM: raw s16le)\n"
	                "zl-hw set NODE 0|1      (output GPIO; env ZL_HW_SET_SOCK)\n");
	return 2;
}

static int cmd_ls(void)
{
	const char *p = getenv("ZL_HW_NODES") ? getenv("ZL_HW_NODES") : ZL_HW_NODES_FILE;
	FILE *f = fopen(p, "re");
	if (!f) { fprintf(stderr, "zl-hw: %s nahi khula (zl-hwd chal raha hai?): %s\n", p, strerror(errno)); return 1; }
	char l[512];
	while (fgets(l, sizeof l, f)) fputs(l, stdout);
	fclose(f);
	return 0;
}

int main(int argc, char **argv)
{
	if (argc < 2) return usage();
	if (!strcmp(argv[1], "ls")) return cmd_ls();
	if (!strcmp(argv[1], "set")) {
		if (argc != 4 || (strcmp(argv[3], "0") && strcmp(argv[3], "1"))) return usage();
		char why[160];
		int e = zl_hw_set(getenv("ZL_HW_SET_SOCK"), argv[2], atoi(argv[3]), why, sizeof why);
		if (e) { fprintf(stderr, "zl-hw: set %s: %s %s\n", argv[2], strerror(-e), why); return 1; }
		printf("%s\n", why);
		return 0;
	}
	int is_cat = !strcmp(argv[1], "cat"), is_rec = !strcmp(argv[1], "record");
	if ((!is_cat && !is_rec && strcmp(argv[1], "stream")) || argc < 3) return usage();
	const char *node = argv[2];
	uint32_t rate = 0; double secs = is_cat ? 2 : 5; long count = is_cat ? 1 : 0; int quiet = 0, cap = 0;
	for (int i = 3; i < argc; i++) {
		if (!strcmp(argv[i], "--quiet")) quiet = 1;
		else if (!strcmp(argv[i], "--cap")) cap = 1;
		else if (i + 1 < argc && !strcmp(argv[i], "--rate")) rate = (uint32_t)strtoul(argv[++i], NULL, 10);
		else if (i + 1 < argc && !strcmp(argv[i], "--secs")) secs = strtod(argv[++i], NULL);
		else if (i + 1 < argc && !strcmp(argv[i], "--count")) count = strtol(argv[++i], NULL, 10);
		else return usage();
	}
	const char *sock = getenv("ZL_HW_SOCK") ? getenv("ZL_HW_SOCK") : ZL_HW_SOCK;
	char why[160] = "";
	int tok = -1;
	if (cap) {
		const char *cs = getenv("ZL_CAP_APP_SOCK") ? getenv("ZL_CAP_APP_SOCK") : ZL_CAP_APP_SOCK;
		struct zl_cap_grant g;
		int e = zl_cap_request(cs, node, ZL_CAP_READ | ZL_CAP_STREAM, rate, &tok, &g, why, sizeof why);
		if (e) { fprintf(stderr, "zl-hw: %s ka token nahi mila: %s %s\n", node, strerror(-e), why); return 1; }
	}
	struct zl_ring_client *c;
	int e = zl_ring_client_connect(sock, "zl-hw", 1000, &c);
	if (e) { fprintf(stderr, "zl-hw: %s: %s (zl-hwd chal raha hai?)\n", sock, strerror(-e)); return 1; }
	struct zl_open_opts o = { .rate_hz = rate, .wait_mode = ZL_WAIT_FUTEX, .history = is_cat ? 1 : 0, .cap_token_fd = tok };
	struct zl_ring_reader *rd; struct zl_stream_info in;
	e = zl_ring_client_open(c, node, &o, &rd, &in, why, sizeof why);
	if (tok >= 0) close(tok);       /* zl-hwd ne verify kar liya; stream ke liye ab zaroori nahi */
	if (e) { fprintf(stderr, "zl-hw: %s nahi khula: %s %s\n", node, strerror(-e), why); zl_ring_client_destroy(c); return 1; }
	int fmt = (int)in.sample_format;
	if (is_rec) {
		quiet = 1;
		if (fmt != ZL_FMT_PCM_S16_48K_1MS)
			printf("# zl-hw record %s %s %u Hz (zl-hwd replay: signal = \"replay\", file = ...)\n# t_ms,values\n", node, zl_hw_format_name(fmt), in.rate_hz);
	}
	if (!quiet || !is_cat)
		fprintf(stderr, "%s: %s, %u Hz, ring %u slots, schema %016llx\n", node, zl_hw_format_name(fmt), in.rate_hz,
		        in.slot_count, (unsigned long long)in.schema_hash);

	size_t maxn = 200000; uint64_t *dts = malloc(maxn * sizeof *dts), *lat = malloc(maxn * sizeof *lat);
	uint64_t n = 0, gaps = 0, first_ts = 0, last_ts = 0; uint32_t last_seq = 0;
	uint64_t end = zl_now_ns() + (uint64_t)(secs * 1e9);
	_Alignas(16) uint8_t buf[256];
	int rc = 0;
	while ((!count || (long)n < count) && zl_now_ns() < end) {
		struct zl_sample_hdr h;
		int len = zl_ring_pop(rd, &h, buf, sizeof buf);
		if (len == -EAGAIN) { zl_ring_wait(rd, zl_now_ns() + 200000000ull); continue; }
		if (len < 0) { fprintf(stderr, "zl-hw: pop: %s\n", strerror(-len)); rc = 1; break; }
		uint64_t now = zl_now_ns();
		if ((size_t)n < maxn) lat[n] = now > h.ts_ns ? now - h.ts_ns : 0;   /* sample ke pal se app tak */
		if (n) {
			if (h.seq != last_seq + 1) gaps++;
			if ((size_t)(n - 1) < maxn && h.ts_ns > last_ts) dts[n - 1] = h.ts_ns - last_ts;
		} else first_ts = h.ts_ns;
		last_seq = h.seq; last_ts = h.ts_ns; n++;
		if (is_rec) {
			double tm = (double)(h.ts_ns - first_ts) / 1e6;
			if (fmt == ZL_FMT_PCM_S16_48K_1MS) fwrite(buf, 1, (size_t)len, stdout);
			else if (fmt == ZL_FMT_VEC3_F32) { const struct zl_hw_vec3 *v = (const void *)buf; printf("%.3f,%.7g,%.7g,%.7g\n", tm, v->x, v->y, v->z); }
			else if (fmt == ZL_FMT_F32) { const struct zl_hw_f32 *v = (const void *)buf; printf("%.3f,%.7g\n", tm, v->v); }
			else if (fmt == ZL_FMT_GPS) { const struct zl_hw_gps *g = (const void *)buf; printf("%.3f,%.8f,%.8f,%.2f,%d,%d\n", tm, g->lat, g->lon, g->alt, (int)g->fix, (int)g->sats); }
		}
		if (!quiet) {
			char line[160]; zl_hw_format_print(fmt, buf, (size_t)len, line, sizeof line);
			printf("%llu.%06llu  seq %-7u %s%s\n", (unsigned long long)(h.ts_ns / 1000000000ull), (unsigned long long)(h.ts_ns / 1000 % 1000000),
			       h.seq, line, (h.flags & ZL_F_RING_LOST) ? "  (kuch samples khoye)" : "");
		}
	}
	if (!is_cat) {
		FILE *so = is_rec ? stderr : stdout;     /* record: stdout pe data, stats stderr pe */
		struct zl_ring_stats st; zl_ring_stats_get(rd, &st);
		double hz = n > 1 ? (double)(n - 1) * 1e9 / (double)(last_ts - first_ts) : 0;
		uint64_t m = n > 1 ? (n - 1 < maxn ? n - 1 : maxn) : 0;
		uint64_t per = in.rate_hz ? 1000000000ull / in.rate_hz : 0;
		for (uint64_t i = 0; i < m; i++) dts[i] = dts[i] > per ? dts[i] - per : per - dts[i];   /* period se kitna hata */
		qsort(dts, m, sizeof *dts, cmp_u64);
		uint64_t ml = n < maxn ? n : maxn;
		qsort(lat, ml, sizeof *lat, cmp_u64);
		fprintf(so, "samples %llu, rate %.1f Hz (maanga %u), seq gaps %llu, khoye %llu\n"
		       "ts jitter p50 %.1f us p99 %.1f us max %.1f us; sample se app tak latency p50 %.1f us p99 %.1f us max %.1f us\n",
		       (unsigned long long)n, hz, in.rate_hz, (unsigned long long)gaps, (unsigned long long)st.lost,
		       m ? dts[m / 2] / 1e3 : 0, m ? dts[m * 99 / 100] / 1e3 : 0, m ? dts[m - 1] / 1e3 : 0,
		       ml ? lat[ml / 2] / 1e3 : 0, ml ? lat[ml * 99 / 100] / 1e3 : 0, ml ? lat[ml - 1] / 1e3 : 0);
	} else if (!n) { fprintf(stderr, "zl-hw: %s se koi sample nahi aaya\n", node); rc = 1; }
	free(dts); free(lat);
	zl_ring_client_close_stream(c, in.stream_id, rd);
	zl_ring_client_destroy(c);
	return rc;
}
