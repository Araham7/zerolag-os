/* zl-hw-test: zl-hwd (Layer 4) ka test: hwmap.toml, sim sensors, rate/decimation, mic + zl-capd token,
 * revoke, open/close leak, SIGTERM. zl-capd aur zl-hwd alag processes, test khud app. Root nahi chahiye.
 * Exit code = FAIL ki ginti.
 */
#define _GNU_SOURCE
#include "zl_hw.h"
#include "zl_cap.h"
#include "zl_ring_hot.h"
#include "zl_ring_ctl.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <math.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

static const char *HW = "/tmp/zl-hw-test.sock", *NODES = "/tmp/zl-hw-test.nodes", *MAP = "/tmp/zl-hw-test.toml";
static const char *APP = "/tmp/zl-hw-test-cap.sock", *VER = "/tmp/zl-hw-test-capv.sock", *CONF = "/tmp/zl-hw-test-caps.conf";
static int fails;
static pid_t hwd_pid, capd_pid;

#define CHECK(c, ...) do { if (!(c)) { printf("    FAIL: " __VA_ARGS__); printf("  (line %d)\n", __LINE__); return 1; } } while (0)
static void result(const char *name, int bad) { printf("%s %s\n", bad ? "FAIL" : "PASS", name); fails += bad; fflush(stdout); }
static void msleep(int ms) { struct timespec ts = { ms / 1000, (long)(ms % 1000) * 1000000L }; nanosleep(&ts, NULL); }

static const char *MAPTEXT =
	"[node.\"/hw/gyro\"]\nsubsystem = \"sim\"\nsignal = \"sine3\"\nformat = \"vec3_f32\"\nunit = \"rad/s\"\nrate_hz_max = 1000\nvalue = 2.0\n"
	"[node.\"/hw/light\"]\nsignal = \"sine3\"\nformat = \"f32\"\nunit = \"lux\"\nrate_hz_max = 10\nvalue = 200\n"
	"[node.\"/hw/mic/0\"]\nsignal = \"tone\"\nformat = \"pcm_s16_48k\"\nunit = \"pcm\"\nrate_hz_max = 1000\nsensitive = true\n"
	"[node.\"/hw/replay\"]\nsignal = \"replay\"\nfile = \"/tmp/zl-hw-test-replay.csv\"\nformat = \"vec3_f32\"\nrate_hz_max = 200\n"
	"[node.\"/hw/replay-nahi\"]\nsignal = \"replay\"\nfile = \"/tmp/zl-hw-test-koi-file-nahi.csv\"\nformat = \"f32\"\nrate_hz_max = 10\n";
static const char *REPLAY = "/tmp/zl-hw-test-replay.csv";

/* ---- 1: hwmap.toml parser ---- */
static int t_hwmap(void)
{
	const char *bad =
		"stray = 1\n"                                                       /* section se pehle key */
		"[node.\"/hw/a\"]  # comment\nsignal = \"const\"\nformat = \"f32\"\nrate_hz_max = 50\nmatch = { name = \"x\" }\nnaya_key = 3\n"
		"[node.\"/dev/b\"]\nsignal = \"const\"\nformat = \"f32\"\nrate_hz_max = 50\n"          /* /hw/ nahi */
		"[node.\"/hw/c\"]\nsignal = \"const\"\nformat = \"float64\"\nrate_hz_max = 50\n"        /* anjaan format */
		"[node.\"/hw/a\"]\nsignal = \"const\"\nformat = \"f32\"\nrate_hz_max = 50\n"            /* do baar */
		"[node.\"/hw/d\"]\nsignal = \"const\"\nformat = \"f32\"\nrate_hz_max = 50\nslots = 100\n" /* 2 ki power nahi */
		"[node.\"/hw/e\"]\nsignal = \"const\"\nformat = \"f32\"\nrate_hz_max = 0\n"             /* rate 0 */
		"[node.\"/hw/f\"]\nformat = \"f32\"\nrate_hz_max = 50\n"                               /* signal nahi */
		"[node.\"/hw/g\"]\nsubsystem = \"iio\"\nsignal = \"const\"\nformat = \"f32\"\nrate_hz_max = 50\n" /* iio abhi nahi */
		"[node.\"/hw/h\"]\nsignal = \"const\"\nformat = \"f32\"\nrate_hz_max = 50\nsensitive = haan\n"    /* galat bool */
		"[sensor.gyro]\n"                                                   /* anjaan section */
		"[node.\"/hw/ok2\"]\nsignal = \"const\"\nformat = \"vec3_f32\"\nrate_hz_max = 3000\nsensitive = true\n";
	struct zl_hw_node_cfg n[8]; int cnt, errs;
	int save = dup(2), dn = open("/dev/null", O_WRONLY);
	dup2(dn, 2); close(dn);
	zl_hwmap_parse(bad, n, 8, &cnt, &errs);
	dup2(save, 2); close(save);
	printf("    galat file: %d sahi nodes, %d galtiyan pakdi\n", cnt, errs);
	CHECK(cnt == 2 && !strcmp(n[0].path, "/hw/a") && !strcmp(n[1].path, "/hw/ok2"), "sahi nodes %d\n", cnt);
	CHECK(errs == 10, "galtiyan %d (10 chahiye)\n", errs);
	CHECK(n[0].slots == 64 && n[1].slots == 4096 && n[1].sensitive == 1 && n[0].cpu == -1, "defaults\n");
	CHECK(zl_hwmap_parse(MAPTEXT, n, 8, &cnt, &errs) == 0 && cnt == 5 && errs == 0 && !strcmp(n[3].file, "/tmp/zl-hw-test-replay.csv") && n[3].loop == 1, "test map\n");
	return 0;
}

/* ---- 2: SHA-256 aur schema hash ---- */
static int t_schema(void)
{
	uint8_t d[32]; zl_hw_sha256("abc", 3, d);
	static const uint8_t want[8] = { 0xba, 0x78, 0x16, 0xbf, 0x8f, 0x01, 0xcf, 0xea };
	CHECK(!memcmp(d, want, 8), "sha256(abc)\n");
	char big[200]; memset(big, 'a', sizeof big); zl_hw_sha256(big, 200, d);   /* do block wala raasta */
	CHECK(d[0] == 0xc2 && d[1] == 0xa9, "sha256(200 x a) %02x%02x\n", d[0], d[1]);
	uint64_t a = zl_hw_schema_hash(ZL_FMT_VEC3_F32, "rad/s"), b = zl_hw_schema_hash(ZL_FMT_VEC3_F32, "m/s2");
	CHECK(a && a != b && a == zl_hw_schema_hash(ZL_FMT_VEC3_F32, "rad/s"), "schema hash\n");
	printf("    vec3 rad/s %016" PRIx64 ", vec3 m/s2 %016" PRIx64 "\n", a, b);
	return 0;
}

struct app { struct zl_ring_client *c; struct zl_ring_reader *rd; struct zl_stream_info in; };
static int app_open(struct app *a, const char *node, uint32_t rate, uint64_t schema, int tok, char *why)
{
	char tmp[160]; if (!why) why = tmp;
	why[0] = 0;
	int e = zl_ring_client_connect(HW, "zl-hw-test", 1000, &a->c);
	if (e) return e;
	struct zl_open_opts o = { .rate_hz = rate, .expect_schema = schema, .cap_token_fd = tok };
	e = zl_ring_client_open(a->c, node, &o, &a->rd, &a->in, why, 160);
	if (e) { zl_ring_client_destroy(a->c); a->c = NULL; }
	return e;
}
static void app_close(struct app *a) { if (!a->c) return; zl_ring_client_close_stream(a->c, a->in.stream_id, a->rd); zl_ring_client_destroy(a->c); a->c = NULL; }

struct meas { uint64_t n, gaps, lost, first, last; double maxabs; uint64_t lat[2048]; };
static void measure(struct app *a, int ms, struct meas *m, void *keep, size_t keep_cap, size_t *kept)
{
	memset(m, 0, sizeof *m);
	uint64_t end = zl_now_ns() + (uint64_t)ms * 1000000ull; uint32_t ls = 0;
	_Alignas(16) uint8_t buf[128];
	if (kept) *kept = 0;
	while (zl_now_ns() < end) {
		struct zl_sample_hdr h;
		int l = zl_ring_pop(a->rd, &h, buf, sizeof buf);
		if (l == -EAGAIN) { zl_ring_wait(a->rd, zl_now_ns() + 50000000ull); continue; }
		if (l < 0) break;
		if (m->n && h.seq != ls + 1) m->gaps++;
		if (!m->n) m->first = h.ts_ns;
		uint64_t now = zl_now_ns();
		if (m->n < 2048) m->lat[m->n] = now > h.ts_ns ? now - h.ts_ns : 0;
		ls = h.seq; m->last = h.ts_ns; m->n++;
		if (h.flags & ZL_F_RING_LOST) m->lost++;
		if (a->in.sample_format == ZL_FMT_VEC3_F32) {
			struct zl_hw_vec3 *v = (void *)buf;
			double x = fabs(v->x) > fabs(v->y) ? fabs(v->x) : fabs(v->y); if (fabs(v->z) > x) x = fabs(v->z);
			if (x > m->maxabs) m->maxabs = x;
		}
		if (keep && kept && (*kept + 1) * (size_t)l <= keep_cap) { memcpy((uint8_t *)keep + *kept * (size_t)l, buf, (size_t)l); (*kept)++; }
	}
}
static int cmp_u64(const void *a, const void *b) { uint64_t x = *(const uint64_t *)a, y = *(const uint64_t *)b; return x < y ? -1 : x > y; }
static double hz(const struct meas *m) { return m->n > 1 ? (double)(m->n - 1) * 1e9 / (double)(m->last - m->first) : 0; }

/* ---- 3: gyro poori rate ---- */
static int t_gyro(void)
{
	struct app a; uint64_t sch = zl_hw_schema_hash(ZL_FMT_VEC3_F32, "rad/s");
	CHECK(app_open(&a, "/hw/gyro", 0, sch, -1, NULL) == 0, "gyro open\n");
	CHECK(a.in.rate_hz == 1000 && a.in.sample_format == ZL_FMT_VEC3_F32 && a.in.schema_hash == sch, "info\n");
	static struct meas m; measure(&a, 1000, &m, NULL, 0, NULL);
	app_close(&a);
	uint64_t nl = m.n < 2048 ? m.n : 2048;
	qsort(m.lat, nl, 8, cmp_u64);
	printf("    sample ke pal se app tak (futex wake): p50 %.1f us, p99 %.1f us, max %.1f us\n", m.lat[nl / 2] / 1e3, m.lat[nl * 99 / 100] / 1e3, m.lat[nl - 1] / 1e3);
	printf("    1 s mein %" PRIu64 " samples, %.1f Hz (ts se), seq gaps %" PRIu64 ", max |value| %.3f (amplitude 2.0)\n", m.n, hz(&m), m.gaps, m.maxabs);
	CHECK(m.n > 700 && m.n < 1100 && fabs(hz(&m) - 1000) < 5, "rate\n");
	CHECK(m.gaps == 0 && m.maxabs > 1.0 && m.maxabs <= 2.0001, "gaps/values\n");
	struct app b;
	CHECK(app_open(&b, "/hw/gyro", 0, sch ^ 1, -1, NULL) == -ENOTSUP, "galat schema khul gaya\n");
	return 0;
}

static int nodes_line(const char *node, char *out, size_t cap);
/* ---- replay: recording file se, loop pe DISCONT ---- */
static int t_replay(void)
{
	struct app a; char why[160];
	CHECK(app_open(&a, "/hw/replay", 0, 0, -1, why) == 0, "replay open: %s\n", why);
	int n = 0, bad = 0, disc = 0, first = -1, wraps_ok = 1, prev = -1;
	uint64_t end = zl_now_ns() + 900000000ull;           /* 200 Hz pe ~180 samples = 100 wali file ~2 baar */
	while (zl_now_ns() < end) {
		struct zl_sample_hdr h; struct zl_hw_vec3 v;
		int l = zl_ring_pop(a.rd, &h, &v, sizeof v);
		if (l == -EAGAIN) { zl_ring_wait(a.rd, zl_now_ns() + 50000000ull); continue; }
		if (l != (int)sizeof v) break;
		int k = (int)lrintf(v.x);
		if (fabsf(v.y + v.x) > 1e-4f || fabsf(v.z - 0.5f) > 1e-6f || k < 0 || k > 99) bad++;
		if (first < 0) first = k;
		else if (k != (prev + 1) % 100) bad++;
		if (h.flags & ZL_F_DISCONT) { disc++; if (k != 0) wraps_ok = 0; }
		prev = k; n++;
	}
	app_close(&a);
	char l[512] = ""; nodes_line("  replay", l, sizeof l);
	int missing = nodes_line("/hw/replay-nahi", l + 256, 256) != 0;
	printf("    100 line ki file, 200 Hz: 0.9 s mein %d samples, galat %d, DISCONT %d (sirf 0 pe: %s), file nahi wala node chhoda: %s\n",
	       n, bad, disc, wraps_ok ? "haan" : "nahi", missing ? "haan" : "nahi");
	printf("    halat: %s", l[0] ? l : "(replay line nahi)\n");
	CHECK(n > 120 && !bad && disc >= 1 && wraps_ok && missing && strstr(l, "samples 100"), "replay\n");
	return 0;
}

static int nodes_line(const char *node, char *out, size_t cap)
{
	FILE *f = fopen(NODES, "r");
	if (!f) return -1;
	char l[512]; int found = -1;
	while (fgets(l, sizeof l, f)) if (!strncmp(l, node, strlen(node)) && l[strlen(node)] == ' ') { snprintf(out, cap, "%s", l); found = 0; }
	fclose(f);
	return found;
}

/* ---- 4: do apps alag rate, decimation ---- */
static int t_rates(void)
{
	struct app fast, s1, s2, odd;
	CHECK(app_open(&fast, "/hw/gyro", 1000, 0, -1, NULL) == 0, "fast\n");
	CHECK(app_open(&s1, "/hw/gyro", 100, 0, -1, NULL) == 0 && s1.in.rate_hz == 100, "100 Hz\n");
	CHECK(app_open(&s2, "/hw/gyro", 100, 0, -1, NULL) == 0 && s2.in.rate_hz == 100, "100 Hz (doosri app)\n");
	CHECK(app_open(&odd, "/hw/gyro", 300, 0, -1, NULL) == 0, "300 Hz\n");
	printf("    1000 Hz, 100 Hz x2, 300 Hz maanga -> mila %u Hz\n", odd.in.rate_hz);
	CHECK(odd.in.rate_hz == 333, "300 maanga to 333 milna chahiye (1000/3)\n");
	static struct meas m1, m2;
	measure(&s1, 1000, &m1, NULL, 0, NULL);
	measure(&s2, 300, &m2, NULL, 0, NULL);
	printf("    100 Hz app: %" PRIu64 " samples/s, %.1f Hz, gaps %" PRIu64 ", max |value| %.3f (average)\n", m1.n, hz(&m1), m1.gaps, m1.maxabs);
	CHECK(m1.n > 70 && m1.n < 110 && fabs(hz(&m1) - 100) < 1 && m1.gaps == 0, "100 Hz rate\n");
	CHECK(m1.maxabs > 1.0 && m1.maxabs <= 2.0001, "average value\n");
	msleep(1200);
	char l[512]; CHECK(nodes_line("/hw/gyro", l, sizeof l) == 0, "nodes file\n");
	printf("    halat: %s", l);
	CHECK(strstr(l, " 1000,100,333\n") && strstr(l, "      4 "), "ek hi 100 Hz ring share hona chahiye, readers 4\n");
	app_close(&fast); app_close(&s1); app_close(&s2); app_close(&odd);
	return 0;
}

/* ---- 5: galat rate aur chhota node ---- */
static int t_limits(void)
{
	struct app a; char why[160];
	int e = app_open(&a, "/hw/gyro", 2000, 0, -1, why);
	printf("    gyro 2000 Hz: %d (%s)\n", e, why);
	CHECK(e == -ERANGE, "max se zyada rate\n");
	CHECK(app_open(&a, "/hw/nahi", 0, 0, -1, NULL) == -ENOENT, "anjaan node\n");
	CHECK(app_open(&a, "/hw/light", 0, 0, -1, NULL) == 0 && a.in.rate_hz == 10, "light\n");
	static struct meas m; measure(&a, 1000, &m, NULL, 0, NULL); app_close(&a);
	printf("    light 10 Hz: %" PRIu64 " samples/s\n", m.n);
	CHECK(m.n >= 8 && m.n <= 11, "light rate\n");
	return 0;
}

/* ---- 6: mic bina token / token ke saath, 1 kHz tone ---- */
static int t_mic(void)
{
	struct app a; char why[160];
	int e = app_open(&a, "/hw/mic/0", 0, 0, -1, why);
	printf("    mic bina token: %d (%s)\n", e, why);
	CHECK(e == -EPERM, "bina token mic khul gaya\n");
	int tok; struct zl_cap_grant g;
	CHECK(zl_cap_request(APP, "/hw/mic/0", ZL_CAP_READ | ZL_CAP_STREAM, 0, &tok, &g, why, sizeof why) == 0, "token: %s\n", why);
	e = app_open(&a, "/hw/mic/0", 500, 0, tok, why);
	printf("    mic 500 Hz (audio decimate nahi hota): %d (%s)\n", e, why);
	CHECK(e == -ERANGE, "mic 500\n");
	CHECK(app_open(&a, "/hw/mic/0", 0, 0, tok, why) == 0, "mic token ke saath: %s\n", why);
	close(tok);
	CHECK(a.in.sample_format == ZL_FMT_PCM_S16_48K_1MS && a.in.rate_hz == 1000, "mic info\n");
	static struct zl_hw_pcm blocks[400]; size_t kept; static struct meas m;
	measure(&a, 300, &m, blocks, sizeof blocks, &kept);
	app_close(&a);
	CHECK(kept >= 100 && m.gaps == 0, "blocks %zu gaps %" PRIu64 "\n", kept, m.gaps);
	int cross = 0, peak = 0, prev = blocks[0].s[0];
	for (size_t i = 0; i < 100; i++) for (int k = 0; k < ZL_HW_PCM_FRAMES; k++) {
		int v = blocks[i].s[k]; if (abs(v) > peak) peak = abs(v);
		if ((prev < 0) != (v < 0)) cross++;
		prev = v;
	}
	printf("    100 blocks (100 ms, 4800 frames): %d zero crossings -> %.0f Hz tone, peak %d (8192 = -12 dBFS)\n", cross, cross / 2.0 / 0.1, peak);
	CHECK(cross >= 196 && cross <= 202 && peak > 8000 && peak <= 8192, "tone\n");
	return 0;
}

/* ---- 7: revoke ---- */
static int t_revoke(void)
{
	int tok; struct zl_cap_grant g; char why[160];
	CHECK(zl_cap_request(APP, "/hw/mic/0", ZL_CAP_READ | ZL_CAP_STREAM, 0, &tok, &g, why, sizeof why) == 0, "token\n");
	struct app a;
	CHECK(app_open(&a, "/hw/mic/0", 0, 0, tok, why) == 0, "open: %s\n", why);
	msleep(200);
	int n = 0; uint64_t t0 = zl_now_ns();
	CHECK(zl_cap_revoke(VER, getuid(), "/hw/mic/0", &n) == 0 && n >= 1, "revoke\n");
	uint64_t sid; uint32_t kind = 0; int got = 0;
	while (zl_now_ns() - t0 < 2000000000ull && !got) {
		if (zl_ring_client_poll_event(a.c, &sid, &kind) == 1 && sid == a.in.stream_id) got = 1;
		else msleep(1);
	}
	uint64_t ms = (zl_now_ns() - t0) / 1000000;
	printf("    revoke ke %" PRIu64 " ms baad app ko event %u (REVOKED = %d)\n", ms, kind, ZL_EV_REVOKED);
	CHECK(got && kind == ZL_EV_REVOKED && ms < 500, "revoke event\n");
	struct app b;
	int e = app_open(&b, "/hw/mic/0", 0, 0, tok, why);
	printf("    usi token se dobara: %d (%s)\n", e, why);
	CHECK(e < 0, "revoke ke baad token chala\n");
	close(tok);
	zl_ring_client_destroy(a.c); zl_ring_detach(a.rd);
	return 0;
}

static int count_fds(pid_t p)
{
	char d[64]; snprintf(d, sizeof d, "/proc/%d/fd", p);
	DIR *dir = opendir(d); if (!dir) return -1;
	int n = 0; struct dirent *e; while ((e = readdir(dir))) if (e->d_name[0] != '.') n++;
	closedir(dir); return n;
}

/* ---- 8: 50 baar kholo/band, kuch na bache ---- */
static int t_leak(void)
{
	msleep(300);
	int f0 = count_fds(hwd_pid);
	for (int i = 0; i < 50; i++) {
		struct app a;
		CHECK(app_open(&a, "/hw/gyro", i % 2 ? 100 : 0, 0, -1, NULL) == 0, "open %d\n", i);
		if (i % 5 == 0) { app_close(&a); continue; }
		zl_ring_client_destroy(a.c); zl_ring_detach(a.rd);      /* bina CLOSE ke chali gayi app */
	}
	msleep(1300);
	int f1 = count_fds(hwd_pid);
	char l[512]; nodes_line("/hw/gyro", l, sizeof l);
	printf("    50 open/close ke baad zl-hwd fds %d -> %d, halat: %s", f0, f1, l);
	CHECK(f0 == f1, "fd leak\n");
	CHECK(strstr(l, "      0 "), "readers 0 nahi\n");
	return 0;
}

/* ---- 9: SIGTERM ---- */
static int t_term(void)
{
	uint64_t t0 = zl_now_ns();
	kill(hwd_pid, SIGTERM);
	int st; waitpid(hwd_pid, &st, 0);
	uint64_t ms = (zl_now_ns() - t0) / 1000000;
	printf("    SIGTERM ke %" PRIu64 " ms baad band, exit %d, socket %s, halat file %s\n", ms, WIFEXITED(st) ? WEXITSTATUS(st) : -1,
	       access(HW, F_OK) ? "hata" : "bacha", access(NODES, F_OK) ? "hata" : "bacha");
	CHECK(WIFEXITED(st) && WEXITSTATUS(st) == 0 && ms < 1000, "exit\n");
	CHECK(access(HW, F_OK) && access(NODES, F_OK), "files bache\n");
	hwd_pid = 0;
	return 0;
}

int main(void)
{
	setvbuf(stdout, NULL, _IOLBF, 0);
	signal(SIGPIPE, SIG_IGN);
	result("1 hwmap.toml parser (galat nodes chhodta hai)", t_hwmap());
	result("2 SHA-256 aur schema hash", t_schema());

	FILE *f = fopen(MAP, "w"); fputs(MAPTEXT, f); fclose(f);
	f = fopen(REPLAY, "w"); fputs("# t_ms,x,y,z\n", f);
	for (int i = 0; i < 100; i++) fprintf(f, "%d,%d,%d,0.5\n", i * 5, i, -i);
	fclose(f);
	f = fopen(CONF, "w"); fprintf(f, "grant uid=%u node=/hw/mic/0\nverifier uid=%u\n", getuid(), getuid()); fclose(f);
	unlink(HW); unlink(APP); unlink(VER);
	if (!(capd_pid = fork())) {
		char *av[] = { "zl-capd", "--config", (char *)CONF, "--app-sock", (char *)APP, "--verify-sock", (char *)VER, "--status", "/tmp/zl-hw-test.caps", NULL };
		_exit(zl_capd_main(9, av));
	}
	for (int i = 0; i < 200 && access(VER, F_OK); i++) msleep(10);
	if (!(hwd_pid = fork())) {
		char *av[] = { "zl-hwd", "--map", (char *)MAP, "--sock", (char *)HW, "--cap-verify-sock", (char *)VER, "--nodes", (char *)NODES, "--no-mlock", NULL };
		_exit(zl_hwd_main(10, av));
	}
	for (int i = 0; i < 300 && access(NODES, F_OK); i++) msleep(10);
	if (access(NODES, F_OK)) { printf("FAIL zl-hwd shuru nahi hua\n"); fails++; goto out; }

	result("3 gyro poori rate (1000 Hz), schema check", t_gyro());
	result("4 do apps alag rate: ek hi 1 kHz source, decimation", t_rates());
	result("5 galat rate, anjaan node, dheema node", t_limits());
	result("6 mic: bina token EPERM, token ke saath 1 kHz tone", t_mic());
	result("7 zl-capd revoke -> stream band", t_revoke());
	result("8 50 open/close, fd leak nahi", t_leak());
	result("9 replay: recording file se, loop pe DISCONT, galat file wala node chhoda", t_replay());
	result("10 SIGTERM pe saaf band", t_term());
out:
	if (hwd_pid) { kill(hwd_pid, SIGKILL); waitpid(hwd_pid, NULL, 0); }
	kill(capd_pid, SIGTERM); waitpid(capd_pid, NULL, 0);
	unlink(MAP); unlink(CONF); unlink(APP); unlink(VER); unlink("/tmp/zl-hw-test.caps");
	printf("%s: %d fail\n", fails ? "FAIL" : "PASS", fails);
	return fails;
}
