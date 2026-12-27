/* zl-audio-test: zl-audiod (mic -> speaker) ka test. zl-capd, zl-hwd (sim mic, 1 kHz tone) aur zl-audiod
 * alag processes; test /audio/out (monitor) padhta hai aur zl-audiod ki halat file. Exit code = FAIL ginti.
 */
#define _GNU_SOURCE
#include "zl_hw.h"
#include "zl_cap.h"
#include "zl_ring_hot.h"
#include "zl_ring_ctl.h"
#include <errno.h>
#include <inttypes.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

int zl_audiod_main(int argc, char **argv);
#define F_SILENCE 0x4000

static const char *HW = "/tmp/zl-at-hw.sock", *NODES = "/tmp/zl-at.nodes", *MAP = "/tmp/zl-at.toml";
static const char *APP = "/tmp/zl-at-cap.sock", *VER = "/tmp/zl-at-capv.sock", *CONF = "/tmp/zl-at-caps.conf";
static const char *OUT = "/tmp/zl-at-audio.sock", *ST = "/tmp/zl-at-audio.status";
static int fails;
static pid_t capd, hwd, aud;
static char cpu_arg[8] = "-1", fifo_arg[8] = "0", prefill_arg[8] = "2";
static int mic_cpu = -1, emu;   /* emu: QEMU TCG, latency/xrun sirf naapo, jaancho mat */

#define CHECK(c, ...) do { if (!(c)) { printf("    FAIL: " __VA_ARGS__); printf("  (line %d)\n", __LINE__); return 1; } } while (0)
static void result(const char *name, int bad) { printf("%s %s\n", bad ? "FAIL" : "PASS", name); fails += bad; fflush(stdout); }
static void msleep(int ms) { struct timespec ts = { ms / 1000, (long)(ms % 1000) * 1000000L }; nanosleep(&ts, NULL); }

static pid_t start_hwd(void)
{
	pid_t p = fork();
	if (!p) {
		char *av[] = { "zl-hwd", "--map", (char *)MAP, "--sock", (char *)HW, "--cap-verify-sock", (char *)VER, "--nodes", (char *)NODES, "--no-mlock", NULL };
		_exit(zl_hwd_main(10, av));
	}
	for (int i = 0; i < 300 && access(HW, F_OK); i++) msleep(10);
	return p;
}

static pid_t start_aud(const char *gain, const char *cap_sock)
{
	unlink(ST);
	pid_t p = fork();
	if (!p) {
		char *av[] = { "zl-audiod", "--hw-sock", (char *)HW, "--cap-sock", (char *)cap_sock, "--out-sock", (char *)OUT, "--status", (char *)ST,
		               "--gain-db", (char *)gain, "--cpu", cpu_arg, "--fifo", fifo_arg, "--prefill", prefill_arg, "--no-mlock", NULL };
		_exit(zl_audiod_main(18, av));
	}
	for (int i = 0; i < 300 && access(ST, F_OK); i++) msleep(10);
	return p;
}
static int stop(pid_t *p, int sig)
{
	if (!*p) return -1;
	kill(*p, sig); int st; waitpid(*p, &st, 0); *p = 0;
	return WIFEXITED(st) ? WEXITSTATUS(st) : 100 + WTERMSIG(st);
}

/* halat file se ek number: "key N" */
static long long stv(const char *key)
{
	FILE *f = fopen(ST, "r"); if (!f) return -1;
	char l[256]; long long v = -1; size_t k = strlen(key);
	while (fgets(l, sizeof l, f)) if (!strncmp(l, key, k) && l[k] == ' ') { v = atoll(l + k + 1); break; }
	fclose(f); return v;
}
static int stline(const char *key, char *out, size_t cap)
{
	FILE *f = fopen(ST, "r"); if (!f) return -1;
	char l[256]; int r = -1; size_t k = strlen(key);
	while (fgets(l, sizeof l, f)) if (!strncmp(l, key, k) && l[k] == ' ') { snprintf(out, cap, "%s", l + k + 1); out[strcspn(out, "\n")] = 0; r = 0; break; }
	fclose(f); return r;
}

struct cap { int n, real, silence, disc, ts_bad, peak, cross, clip; uint64_t first_real_ns; };
/* monitor /audio/out se ms tak padho */
static int capture(int ms, struct cap *c)
{
	memset(c, 0, sizeof *c);
	struct zl_ring_client *cl; struct zl_ring_reader *rd; struct zl_stream_info in; char why[160];
	if (zl_ring_client_connect(OUT, "zl-audio-test", 1000, &cl)) return -1;
	struct zl_open_opts o = { 0 };
	o.cap_token_fd = -1;
	int e = zl_ring_client_open(cl, "/audio/out", &o, &rd, &in, why, sizeof why);
	if (e) { zl_ring_client_destroy(cl); return e; }
	uint64_t end = zl_now_ns() + (uint64_t)ms * 1000000ull, last_ts = 0; int prev = 0, have_prev = 0;
	while (zl_now_ns() < end) {
		struct zl_sample_hdr h; struct zl_hw_pcm p;
		int l = zl_ring_pop(rd, &h, &p, sizeof p);
		if (l == -EAGAIN) { zl_ring_wait(rd, zl_now_ns() + 50000000ull); continue; }
		if (l != (int)sizeof p) break;
		c->n++;
		if (h.flags & F_SILENCE) { c->silence++; have_prev = 0; last_ts = 0; continue; }
		if (!c->real) c->first_real_ns = zl_now_ns();
		c->real++;
		if (h.flags & ZL_F_DISCONT) c->disc++;
		else if (last_ts && h.ts_ns - last_ts != 1000000ull) c->ts_bad++;      /* mic blocks 1 ms ke: drop/dup pakdo */
		last_ts = h.ts_ns;
		for (int k = 0; k < ZL_HW_PCM_FRAMES; k++) {
			int v = p.s[k];
			if (abs(v) > c->peak) c->peak = abs(v);
			if (v >= 32767 || v <= -32768) c->clip++;
			if (have_prev && (prev < 0) != (v < 0)) c->cross++;
			prev = v; have_prev = 1;
		}
	}
	zl_ring_client_close_stream(cl, in.stream_id, rd);
	zl_ring_client_destroy(cl);
	return 0;
}

static int t_run(void)
{
	msleep(1500);
	char mic[160]; stline("mic", mic, sizeof mic);
	long long played = stv("played"), xr = stv("xruns"), late = stv("late_ticks");
	printf("    1.5 s baad: mic \"%s\", played %lld, xruns %lld, late ticks %lld\n", mic, played, xr, late);
	CHECK(!strncmp(mic, "chalu", 5), "mic chalu nahi\n");
	CHECK(played > 800 && (emu || xr <= 3), "played/xruns\n");
	return 0;
}

static int t_latency(void)
{
	char l[160]; stline("latency_us", l, sizeof l);
	unsigned p50 = 0, p99 = 0, p999 = 0; unsigned long long mx = 0;
	sscanf(l, "p50 %u p99 %u p999 %u max %llu", &p50, &p99, &p999, &mx);
	printf("    mic sample ke pal se speaker tak: p50 %u us, p99 %u us, p99.9 %u us, max %llu us\n", p50, p99, p999, mx);
	unsigned w50 = 0, w99 = 0, w999 = 0; unsigned long long wmx = 0; stline("wake_us", l, sizeof l);
	sscanf(l, "p50 %u p99 %u p999 %u max %llu", &w50, &w99, &w999, &wmx);
	printf("    speaker thread tick se kitna der jaaga: p50 %u us, p99 %u us, p99.9 %u us, max %llu us\n", w50, w99, w999, wmx);
	int pf = atoi(prefill_arg);
	CHECK(p50 >= 1000 && (emu || p50 < (unsigned)(pf + 2) * 1000), "p50 (prefill + 2 ms se kam chahiye)\n");
	return 0;
}

static int t_integrity(void)
{
	struct cap c; CHECK(capture(500, &c) == 0, "monitor\n");
	double hz = c.cross / 2.0 / (c.real * 0.001);
	printf("    500 ms monitor: %d blocks (%d asli, %d chup), ts mein drop/dup %d, peak %d (8192 x -6 dB = 4106), tone %.0f Hz\n",
	       c.n, c.real, c.silence, c.ts_bad, c.peak, hz);
	CHECK(c.real > 400 && (emu || c.ts_bad == 0), "blocks\n");
	CHECK(c.peak >= 4100 && c.peak <= 4110, "gain\n");
	CHECK(hz > 990 && hz < 1010, "tone\n");
	return 0;
}

static int t_limiter(void)
{
	stop(&aud, SIGTERM);
	aud = start_aud("12", APP);
	msleep(800);
	struct cap c; CHECK(capture(400, &c) == 0, "monitor\n");
	long long lim = stv("limited");
	printf("    +12 dB (8192 -> 32690 hota): peak %d (limit 0.9 = 29490), clip %d, limiter blocks %lld\n", c.peak, c.clip, lim);
	CHECK(c.peak <= 29490 && c.peak > 29000 && c.clip == 0 && lim > 0, "limiter\n");
	return 0;
}

static int t_hwd_crash(void)
{
	long long x0 = stv("xruns");
	kill(hwd, SIGKILL); waitpid(hwd, NULL, 0); hwd = 0;
	msleep(500);
	long long x1 = stv("xruns"), sil0 = stv("silence");
	CHECK(kill(aud, 0) == 0, "zl-audiod mar gaya\n");
	uint64_t t0 = zl_now_ns();
	unlink(HW);
	hwd = start_hwd();
	struct cap c; capture(1500, &c);
	uint64_t ms = c.first_real_ns ? (c.first_real_ns - t0) / 1000000 : 0;
	msleep(600);
	long long rc = stv("mic_reconnects"), sil1 = stv("silence");
	char mic[160]; stline("mic", mic, sizeof mic);
	printf("    zl-hwd kill -9: xruns %lld -> %lld, zl-audiod zinda (chup bajaya); naya zl-hwd ke %" PRIu64 " ms baad awaaz wapas, DISCONT %d, mic reconnects %lld, mic \"%s\"\n",
	       x0, x1, ms, c.disc, rc, mic);
	CHECK(x1 > x0 && sil1 >= sil0, "xrun nahi gina\n");
	CHECK(c.first_real_ns && ms < 1500 && !strncmp(mic, "chalu", 5), "awaaz wapas nahi aayi\n");
	CHECK(c.disc >= 1 || rc >= 1, "reconnect ka nishaan nahi\n");
	return 0;
}

static int t_no_token(void)
{
	stop(&aud, SIGTERM);
	aud = start_aud("0", "/tmp/zl-at-koi-capd-nahi.sock");
	msleep(700);
	char mic[160]; stline("mic", mic, sizeof mic);
	long long played = stv("played"), xr = stv("xruns"), sil = stv("silence");
	printf("    zl-capd nahi: mic \"%s\", played %lld, xruns %lld, chup %lld\n", mic, played, xr, sil);
	CHECK(!strncmp(mic, "ijazat_nahi", 11) && played == 0 && xr == 0 && sil > 300, "bina token\n");
	return 0;
}

static int t_term(void)
{
	uint64_t t0 = zl_now_ns();
	int ex = stop(&aud, SIGTERM);
	uint64_t ms = (zl_now_ns() - t0) / 1000000;
	printf("    SIGTERM ke %" PRIu64 " ms baad band, exit %d, socket %s\n", ms, ex, access(OUT, F_OK) ? "hata" : "bacha");
	CHECK(ex == 0 && ms < 3000 && access(OUT, F_OK), "term\n");
	return 0;
}

int main(int argc, char **argv)
{
	setvbuf(stdout, NULL, _IOLBF, 0);
	signal(SIGPIPE, SIG_IGN);
	if (argc >= 3) { snprintf(cpu_arg, sizeof cpu_arg, "%s", argv[1]); snprintf(fifo_arg, sizeof fifo_arg, "%s", argv[2]); }
	if (argc >= 4) snprintf(prefill_arg, sizeof prefill_arg, "%s", argv[3]);
	if (argc >= 5) mic_cpu = atoi(argv[4]);
	if (argc >= 6 && !strcmp(argv[5], "emu")) emu = 1;
	if (emu) printf("    emulator mode: latency, xrun aur drop sirf naape jaayenge (TCG ki ghadi asli nahi)\n");
	FILE *f = fopen(MAP, "w");
	fputs("[node.\"/hw/mic/0\"]\nsignal = \"tone\"\nformat = \"pcm_s16_48k\"\nunit = \"pcm\"\nrate_hz_max = 1000\nsensitive = true\n", f);
	if (mic_cpu >= 0) fprintf(f, "cpu = %d\nfifo = %d\n", mic_cpu, atoi(fifo_arg));   /* mic producer bhi RT CPU pe */
	fclose(f);
	f = fopen(CONF, "w"); fprintf(f, "grant uid=%u node=/hw/mic/0\nverifier uid=%u\n", getuid(), getuid()); fclose(f);
	unlink(HW); unlink(APP); unlink(VER); unlink(OUT);
	if (!(capd = fork())) {
		char *av[] = { "zl-capd", "--config", (char *)CONF, "--app-sock", (char *)APP, "--verify-sock", (char *)VER, "--status", "/tmp/zl-at.caps", NULL };
		_exit(zl_capd_main(9, av));
	}
	for (int i = 0; i < 200 && access(VER, F_OK); i++) msleep(10);
	hwd = start_hwd();
	aud = start_aud("-6", APP);
	printf("    speaker + mic thread: CPU %s, FIFO %s; zl-hwd mic producer: CPU %d; prefill %s periods (1 ms)\n", cpu_arg, fifo_arg, mic_cpu, prefill_arg);
	result("1 mic -> speaker chalu, xruns nahi", t_run());
	result("2 latency: mic ke pal se speaker tak", t_latency());
	result("3 monitor: koi block drop/dup nahi, -6 dB gain, 1 kHz", t_integrity());
	result("4 limiter: +12 dB pe bhi clip nahi", t_limiter());
	result("5 zl-hwd kill -9: chup bajta hai, wapas aane pe awaaz", t_hwd_crash());
	result("6 bina token: mic nahi, chup, crash nahi", t_no_token());
	result("7 SIGTERM pe saaf band", t_term());
	stop(&aud, SIGKILL); stop(&hwd, SIGTERM); stop(&capd, SIGTERM);
	unlink(MAP); unlink(CONF); unlink(ST); unlink("/tmp/zl-at.caps");
	printf("%s: %d fail\n", fails ? "FAIL" : "PASS", fails);
	return fails;
}
