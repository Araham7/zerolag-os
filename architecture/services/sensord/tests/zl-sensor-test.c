/* zl-sensor-test: zl-sensord (gyro + accel -> /hw/orientation) ka test. zl-hwd ka sim board ek jaana-pehchana
 * ghumav banata hai (roll = 0.5 sin(2 pi 0.25 T), yaw = 0.5 T, gyro x pe 0.02 rad/s bias), test usi sach se
 * filter ka error naapta hai. zl-hwd aur zl-sensord alag processes. Exit code = FAIL ginti.
 */
#define _GNU_SOURCE
#include "zl_hw.h"
#include "zl_ring_hot.h"
#include "zl_ring_ctl.h"
#include <errno.h>
#include <inttypes.h>
#include <math.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

int zl_sensord_main(int argc, char **argv);

static const char *HW = "/tmp/zl-st-hw.sock", *NODES = "/tmp/zl-st.nodes", *MAP = "/tmp/zl-st.toml";
static const char *OUT = "/tmp/zl-st-sensor.sock", *ST = "/tmp/zl-st.status";
static int fails;
static double fused_max;
static pid_t hwd, sd;
static char cpu_arg[8] = "-1", fifo_arg[8] = "0";
static const double D = 57.29577951308232;

#define CHECK(c, ...) do { if (!(c)) { printf("    FAIL: " __VA_ARGS__); printf("  (line %d)\n", __LINE__); return 1; } } while (0)
static void result(const char *name, int bad) { printf("%s %s\n", bad ? "FAIL" : "PASS", name); fails += bad; fflush(stdout); }
static void msleep(int ms) { struct timespec ts = { ms / 1000, (long)(ms % 1000) * 1000000L }; nanosleep(&ts, NULL); }
static double wrap(double a) { while (a > M_PI) a -= 2 * M_PI; while (a < -M_PI) a += 2 * M_PI; return a; }
static int cmp_u64(const void *a, const void *b) { uint64_t x = *(const uint64_t *)a, y = *(const uint64_t *)b; return x < y ? -1 : x > y; }

static pid_t start_hwd(void)
{
	pid_t p = fork();
	if (!p) {
		char *av[] = { "zl-hwd", "--map", (char *)MAP, "--sock", (char *)HW, "--cap-verify-sock", "/tmp/zl-st-none", "--nodes", (char *)NODES, "--no-mlock", NULL };
		_exit(zl_hwd_main(10, av));
	}
	for (int i = 0; i < 300 && access(HW, F_OK); i++) msleep(10);
	return p;
}
static pid_t start_sd(const char *beta)
{
	unlink(ST);
	pid_t p = fork();
	if (!p) {
		char *av[] = { "zl-sensord", "--hw-sock", (char *)HW, "--out-sock", (char *)OUT, "--status", (char *)ST, "--beta", (char *)beta,
		               "--rate", "200", "--cpu", cpu_arg, "--fifo", fifo_arg, "--no-mlock", NULL };
		_exit(zl_sensord_main(16, av));
	}
	for (int i = 0; i < 300 && access(ST, F_OK); i++) msleep(10);
	return p;
}
static int stop(pid_t *p, int sig) { if (!*p) return -1; kill(*p, sig); int st; waitpid(*p, &st, 0); *p = 0; return WIFEXITED(st) ? WEXITSTATUS(st) : 100 + WTERMSIG(st); }
static long long stv(const char *key)
{
	FILE *f = fopen(ST, "r"); if (!f) return -1;
	char l[256]; long long v = -1; size_t k = strlen(key);
	while (fgets(l, sizeof l, f)) if (!strncmp(l, key, k) && l[k] == ' ') { v = atoll(l + k + 1); break; }
	fclose(f); return v;
}

struct res { int n, gaps, settling, disc; double roll_rms, roll_max, pitch_max, yaw_drift, roll_end; uint64_t lat50, lat99; uint64_t first_ns; };
/* /hw/orientation padho, skip_ms ke baad sach se milao */
static int run(int ms, int skip_ms, struct res *r)
{
	memset(r, 0, sizeof *r);
	struct zl_ring_client *c; struct zl_ring_reader *rd; struct zl_stream_info in; char why[160];
	if (zl_ring_client_connect(OUT, "zl-sensor-test", 1000, &c)) return -1;
	struct zl_open_opts o = { .cap_token_fd = -1, .expect_schema = zl_hw_schema_hash(ZL_FMT_ORIENT, "rad") };
	int e = zl_ring_client_open(c, "/hw/orientation", &o, &rd, &in, why, sizeof why);
	if (e) { zl_ring_client_destroy(c); return e; }
	static uint64_t lat[20000]; int nl = 0;
	uint64_t t0 = zl_now_ns(), end = t0 + (uint64_t)ms * 1000000ull; uint32_t ls = 0; double se = 0; int ne = 0, have_yaw0 = 0; double yaw_off = 0;
	while (zl_now_ns() < end) {
		struct zl_sample_hdr h; struct zl_hw_orient q;
		int l = zl_ring_pop(rd, &h, &q, sizeof q);
		if (l == -EAGAIN) { zl_ring_wait(rd, zl_now_ns() + 50000000ull); continue; }
		if (l != (int)sizeof q) break;
		uint64_t now = zl_now_ns();
		if (!r->n) r->first_ns = now;
		if (r->n && h.seq != ls + 1) r->gaps++;
		ls = h.seq; r->n++;
		if (h.flags & ZL_F_DISCONT) r->disc++;
		if (nl < 20000) lat[nl++] = now - h.ts_ns;
		if (q.flags & ZL_ORIENT_SETTLING) { r->settling++; continue; }
		if (now - t0 < (uint64_t)skip_ms * 1000000ull) continue;
		double T = (double)h.ts_ns * 1e-9;
		double roll = 0.5 * sin(2 * M_PI * 0.25 * T), yaw = 0.5 * T;
		double er = fabs(wrap(q.roll - roll)), ep = fabs(q.pitch);
		if (!have_yaw0) { yaw_off = wrap(q.yaw - yaw); have_yaw0 = 1; }
		double ey = fabs(wrap(q.yaw - yaw - yaw_off));
		se += er * er; ne++;
		if (er > r->roll_max) r->roll_max = er;
		if (ep > r->pitch_max) r->pitch_max = ep;
		r->yaw_drift = ey; r->roll_end = er;
	}
	zl_ring_client_close_stream(c, in.stream_id, rd);
	zl_ring_client_destroy(c);
	r->roll_rms = ne ? sqrt(se / ne) : 0;
	qsort(lat, (size_t)nl, 8, cmp_u64);
	r->lat50 = nl ? lat[nl / 2] : 0; r->lat99 = nl ? lat[nl * 99 / 100] : 0;
	return 0;
}

static int t_fused(void)
{
	struct res r; CHECK(run(6000, 1000, &r) == 0, "open\n");
	printf("    beta 0.1, 6 s: roll error RMS %.2f, max %.2f deg; pitch max %.2f deg; yaw bhatkav (5 s) %.2f deg\n",
	       r.roll_rms * D, r.roll_max * D, r.pitch_max * D, r.yaw_drift * D);
	fused_max = r.roll_max;
	CHECK(r.roll_max * D < 2.0 && r.pitch_max * D < 2.0, "roll/pitch error 2 deg se zyada\n");
	CHECK(r.yaw_drift * D < 5.0, "yaw\n");
	return 0;
}

static int t_rate(void)
{
	struct res r; CHECK(run(2000, 0, &r) == 0, "open\n");
	printf("    2 s mein %d samples (200 Hz), seq gaps %d; gyro sample se app tak p50 %.0f us, p99 %.0f us\n",
	       r.n, r.gaps, r.lat50 / 1e3, r.lat99 / 1e3);
	CHECK(r.n > 300 && r.n < 420 && r.gaps == 0, "rate\n");
	return 0;
}

static int t_gyro_only(void)
{
	stop(&sd, SIGTERM);
	sd = start_sd("0");
	msleep(300);
	struct res r; CHECK(run(6000, 0, &r) == 0, "open\n");
	printf("    beta 0 (sirf gyro, bias 0.02 rad/s): roll error max %.2f deg, fusion se %.1fx zyada (yaw ghoomne se bias ka error gol ghoomta hai, ~bias/yaw rate = 2.3 deg)\n",
	       r.roll_max * D, fused_max > 0 ? r.roll_max / fused_max : 0);
	CHECK(r.roll_max > 4 * fused_max && r.roll_max * D > 1.5, "bias ka asar nahi dikha\n");
	stop(&sd, SIGTERM);
	sd = start_sd("0.1");
	return 0;
}

static int t_hwd_crash(void)
{
	msleep(500);
	long long r0 = stv("resets"), o0 = stv("out");
	kill(hwd, SIGKILL); waitpid(hwd, NULL, 0); hwd = 0;
	msleep(500);
	long long o1 = stv("out");
	CHECK(kill(sd, 0) == 0, "zl-sensord mar gaya\n");
	unlink(HW);
	uint64_t t0 = zl_now_ns();
	hwd = start_hwd();
	struct res r; run(3000, 1500, &r);
	uint64_t ms = r.first_ns ? (r.first_ns - t0) / 1000000 : 0;
	msleep(600);
	long long r1 = stv("resets"), o2 = stv("out");
	printf("    zl-hwd kill -9: out %lld -> %lld (ruka), naye zl-hwd ke %" PRIu64 " ms baad output, filter resets %lld -> %lld, phir roll error max %.2f deg\n",
	       o0, o1, ms, r0, r1, r.roll_max * D);
	CHECK(o2 > o1 && r.n > 100 && ms < 1500, "output wapas nahi aaya\n");
	CHECK(r.roll_max * D < 2.0, "restart ke baad error\n");
	return 0;
}

static int t_term(void)
{
	uint64_t t0 = zl_now_ns();
	int ex = stop(&sd, SIGTERM);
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
	FILE *f = fopen(MAP, "w");
	fputs("[node.\"/hw/gyro\"]\nsignal = \"motion_gyro\"\nformat = \"vec3_f32\"\nunit = \"rad/s\"\nrate_hz_max = 1000\n"
	      "[node.\"/hw/accel\"]\nsignal = \"motion_accel\"\nformat = \"vec3_f32\"\nunit = \"m/s2\"\nrate_hz_max = 400\n", f);
	fclose(f);
	unlink(HW); unlink(OUT);
	hwd = start_hwd();
	sd = start_sd("0.1");
	printf("    fusion thread: CPU %s, FIFO %s\n", cpu_arg, fifo_arg);
	msleep(300);
	result("1 fusion: roll/pitch sach se 2 deg ke andar, yaw kam bhatke", t_fused());
	result("2 /hw/orientation 200 Hz, seq gap nahi, latency", t_rate());
	result("3 sirf gyro (beta 0): bias se bhatakta hai", t_gyro_only());
	result("4 zl-hwd kill -9: zl-sensord zinda, wapas aane pe sahi", t_hwd_crash());
	result("5 SIGTERM pe saaf band", t_term());
	stop(&sd, SIGKILL); stop(&hwd, SIGTERM);
	unlink(MAP); unlink(ST);
	printf("%s: %d fail\n", fails ? "FAIL" : "PASS", fails);
	return fails;
}
