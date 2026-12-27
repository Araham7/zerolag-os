/* zl-log-test: libzl-log + zl-logd ka test. Exit code = FAIL ginti. */
#define _GNU_SOURCE
#include "zl_log.h"
#include "zl_ring_hot.h"
#include <errno.h>
#include <inttypes.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

static int fails;
#define CHECK(c, ...) do { if (!(c)) { printf("    FAIL: " __VA_ARGS__); printf("  (line %d)\n", __LINE__); return 1; } } while (0)
static void result(const char *name, int bad) { printf("%s %s\n", bad ? "FAIL" : "PASS", name); fails += bad; fflush(stdout); }
static void msleep(int ms) { struct timespec ts = { ms / 1000, (long)(ms % 1000) * 1000000L }; nanosleep(&ts, NULL); }
static const char *LOGF = "/tmp/zl-lt.log";

static int count_in(const char *file, const char *needle)
{
	FILE *f = fopen(file, "r"); if (!f) return -1;
	char l[1024]; int n = 0;
	while (fgets(l, sizeof l, f)) if (strstr(l, needle)) n++;
	fclose(f); return n;
}

/* ---- 1: format, snprintf se milao ---- */
#define FMT1(want, fmt, ...) do { char a[256], b[256]; \
	const struct zl_log_arg ar[] = { zl__ai(0) __VA_OPT__(, ZL__CAT(ZL__M, ZL__N(__VA_ARGS__))(__VA_ARGS__)) }; \
	zl_log_format(fmt, ZL__N(__VA_ARGS__), ar + 1, NULL, a, sizeof a); \
	if (want) snprintf(b, sizeof b, "%s", (const char *)want); else snprintf(b, sizeof b, fmt __VA_OPT__(,) __VA_ARGS__); \
	if (strcmp(a, b)) { printf("    mismatch: [%s] vs [%s]\n", a, b); bad++; } total++; } while (0)
static int t_format(void)
{
	int bad = 0, total = 0;
	long long ll = -1234567890123LL; unsigned long long ull = 18446744073709551615ULL; size_t z = 4096; int neg = -42;
	FMT1(NULL, "plain text");
	FMT1(NULL, "int %d neg %d", 7, neg);
	FMT1(NULL, "ll %lld ull %llu z %zu", ll, ull, z);
	FMT1(NULL, "hex %x %X %#x oct %o", 255u, 3054u, 255u, 8u);
	FMT1(NULL, "pad [%05d] [%-6d] [%+d]", 42, 7, 3);
	FMT1(NULL, "float %f %.3f %e %g", 1.5, 3.14159, 12345.678, 0.0001);
	FMT1(NULL, "str [%s] [%-8s] [%.3s]", "hello", "ab", "abcdef");
	FMT1(NULL, "char %c pct 100%%", 'Z');
	FMT1(NULL, "u8 %u i16 %d", (unsigned char)200, (short)-300);
	{ char a[64]; zl_log_format("args kam %d", 0, NULL, NULL, a, sizeof a); if (strcmp(a, "args kam <?>")) { printf("    mismatch: [%s]\n", a); bad++; } total++; }
	FMT1(NULL, "%d %d %d %d %d %d %d %d", 1, 2, 3, 4, 5, 6, 7, 8);
	printf("    %d formats snprintf se milaye, %d alag\n", total, bad);
	CHECK(bad == 0, "format\n");
	return 0;
}

/* ---- 2: speed ---- */
static int cmp_u64(const void *a, const void *b) { uint64_t x = *(const uint64_t *)a, y = *(const uint64_t *)b; return x < y ? -1 : x > y; }
static int t_speed(void)
{
	zl_log_thread_init("speed", 4096);
	struct zl_log_stats s0; zl_log_get_stats(&s0);
	const int N = 1000000;
	static uint64_t dt[1000000];
	uint64_t t0 = zl_now_ns();
	for (int i = 0; i < N; i++) {
		uint64_t a = zl_now_ns();
		ZL_LOG(ZL_I, "speed %d %f %s", i, i * 0.5, "abc");
		dt[i] = zl_now_ns() - a;
	}
	uint64_t total = zl_now_ns() - t0;
	zl_log_flush();
	struct zl_log_stats s1; zl_log_get_stats(&s1);
	qsort(dt, N, 8, cmp_u64);
	uint64_t w = s1.written - s0.written, d = s1.dropped - s0.dropped;
	printf("    10 lakh ZL_LOG (3 args): %.0f ns/call (clock ke saath), p50 %" PRIu64 " ns, p99.9 %" PRIu64 " ns, max %.1f us; likhe %" PRIu64 ", chhoote %" PRIu64 "\n",
	       (double)total / N, dt[N / 2], dt[N - N / 1000], dt[N - 1] / 1e3, w, d);
	CHECK(w + d == (uint64_t)N, "written + dropped != N\n");
	CHECK(dt[N / 2] < 2000, "call bahut dheema\n");
	return 0;
}

/* ---- 3: chhota ring, burst: chhoote gine jaate hain ---- */
static void *burst_thread(void *arg)
{
	(void)arg;
	zl_log_thread_init("burst", 64);
	for (int i = 0; i < 2000; i++) ZL_LOG(ZL_I, "burst %d", i);
	msleep(30);
	ZL_LOG(ZL_I, "burst khatam");             /* bache drops ki ginti isi pe lagti hai */
	return NULL;
}
static int sum_dropped(const char *file)
{
	FILE *f = fopen(file, "r"); if (!f) return -1;
	char l[1024]; int s = 0;
	while (fgets(l, sizeof l, f)) { char *p = strstr(l, "burst: ("); if (p) s += atoi(p + 8); }
	fclose(f); return s;
}
static int t_burst(void)
{
	zl_log_flush();
	pthread_t th; pthread_create(&th, NULL, burst_thread, NULL); pthread_join(th, NULL);
	zl_log_flush();
	int got = count_in(LOGF, "burst: burst ") - count_in(LOGF, "burst khatam");
	int drop = sum_dropped(LOGF);
	printf("    64-slot ring, 2000 logs tez: %d pahunche + %d chhoote (\"N log chhoote\" lines se) = %d\n", got, drop, got + drop);
	CHECK(got + drop == 2000 && drop > 0 && got >= 64, "ginti\n");
	return 0;
}

/* ---- 4: 4 threads, sab pahunche, har thread ka order sahi ---- */
static void *mt_thread(void *arg)
{
	long k = (long)arg; char nm[16]; snprintf(nm, sizeof nm, "mt%ld", k);
	zl_log_thread_init(nm, 4096);
	for (int i = 0; i < 1000; i++) { ZL_LOG(ZL_I, "mt k=%ld i=%d", k, i); if (i % 50 == 0) msleep(1); }
	return NULL;
}
static int t_threads(void)
{
	pthread_t th[4];
	for (long k = 0; k < 4; k++) pthread_create(&th[k], NULL, mt_thread, (void *)k);
	for (int k = 0; k < 4; k++) pthread_join(th[k], NULL);
	zl_log_flush();
	FILE *f = fopen(LOGF, "r"); CHECK(f, "file\n");
	char l[1024]; int last[4] = { -1, -1, -1, -1 }, n = 0, order_bad = 0;
	while (fgets(l, sizeof l, f)) {
		char *p = strstr(l, ": mt k="); if (!p) continue;
		int k, i; if (sscanf(p, ": mt k=%d i=%d", &k, &i) != 2 || k < 0 || k > 3) continue;
		if (i != last[k] + 1) order_bad++;
		last[k] = i; n++;
	}
	fclose(f);
	printf("    4 threads x 1000: %d lines, order galat %d\n", n, order_bad);
	CHECK(n == 4000 && order_bad == 0, "threads\n");
	return 0;
}

/* ---- 5: zl-logd: do processes, naam kernel se, rotation ---- */
static pid_t start_logd(const char *sock, const char *file, const char *kb)
{
	pid_t p = fork();
	if (!p) { char *av[] = { "zl-logd", "--sock", (char *)sock, "--file", (char *)file, "--max-kb", (char *)kb, NULL }; _exit(zl_logd_main(7, av)); }
	for (int i = 0; i < 200 && access(sock, F_OK); i++) msleep(10);
	return p;
}
static pid_t child_logger(const char *name, const char *sink, int n, int errfd)
{
	pid_t p = fork();
	if (!p) {
		if (errfd >= 0) dup2(errfd, 2);
		setenv("ZL_LOG_SINK", sink, 1);
		/* naya process: library ki state fork se aayi hai, isliye exec jaisa saaf shuru nahi; isi wajah se
		   child khud exec karta hai */
		char nb[16]; snprintf(nb, sizeof nb, "%d", n);
		execl("/proc/self/exe", name, "--child", name, nb, (char *)NULL);
		_exit(99);
	}
	return p;
}
static int t_logd(void)
{
	const char *S = "/tmp/zl-lt-logd.sock", *F = "/tmp/zl-lt-logd/zl.log", *F1 = "/tmp/zl-lt-logd/zl.log.1";
	char sink[128]; snprintf(sink, sizeof sink, "logd:%s", S);
	/* hissa 1: badi file (rotation nahi), do processes saath: sab lines, naam aur pid kernel se */
	unlink(F); unlink(F1);
	pid_t d = start_logd(S, F, "1024");
	pid_t a = child_logger("app-a", sink, 300, -1), b = child_logger("app-b", sink, 300, -1);
	int sa, sb; waitpid(a, &sa, 0); waitpid(b, &sb, 0);
	msleep(200);
	kill(d, SIGTERM); waitpid(d, NULL, 0);
	char wa[64], wb[64]; snprintf(wa, sizeof wa, "app-a[%d:", (int)a); snprintf(wb, sizeof wb, "app-b[%d:", (int)b);
	int na = count_in(F, wa), nb = count_in(F, wb);
	printf("    zl-logd, do processes saath: app-a %d/300, app-b %d/300 lines, naam + pid kernel wale\n", na, nb);
	CHECK(WIFEXITED(sa) && WEXITSTATUS(sa) == 0 && WIFEXITED(sb) && WEXITSTATUS(sb) == 0, "child exit\n");
	CHECK(na == 300 && nb == 300, "lines\n");
	/* hissa 2: rotation: 4 KB had, ek process 300 lines */
	unlink(F); unlink(F1);
	d = start_logd(S, F, "4");
	pid_t c = child_logger("app-b", sink, 300, -1);
	waitpid(c, NULL, 0); msleep(200);
	kill(d, SIGTERM); waitpid(d, NULL, 0);
	struct stat s1, s2; int h1 = !stat(F, &s1), h2 = !stat(F1, &s2);
	int last = count_in(F, "n=299") + count_in(F1, "n=299");
	printf("    rotation (4 KB): zl.log %lld B, zl.log.1 %s %lld B, aakhri line %s\n", h1 ? (long long)s1.st_size : -1LL,
	       h2 ? "hai" : "nahi", h2 ? (long long)s2.st_size : 0LL, last == 1 ? "bachi" : "nahi");
	CHECK(h1 && h2 && s1.st_size <= 4096 + 8192 && s2.st_size > 4096 && s2.st_size <= 4096 + 8192 && last == 1, "rotation\n");
	return 0;
}

/* ---- 6: zl-logd nahi: stderr pe ---- */
static int t_fallback(void)
{
	int pp[2]; if (pipe(pp)) return 1;
	pid_t c = child_logger("app-c", "logd:/tmp/zl-lt-koi-nahi.sock", 3, pp[1]);
	close(pp[1]);
	char buf[4096]; size_t o = 0; ssize_t r;
	while ((r = read(pp[0], buf + o, sizeof buf - 1 - o)) > 0) o += (size_t)r;
	buf[o] = 0; close(pp[0]); waitpid(c, NULL, 0);
	int ok = strstr(buf, "app-c[") && strstr(buf, "n=2");
	printf("    zl-logd nahi chal raha: stderr pe aaya: %s\n", ok ? "haan" : "nahi");
	CHECK(ok, "fallback\n");
	return 0;
}

int main(int argc, char **argv)
{
	if (argc >= 4 && !strcmp(argv[1], "--child")) {           /* t_logd / t_fallback ka child */
		prctl(PR_SET_NAME, argv[2]);                           /* exec ne comm "exe" kar diya tha */
		zl_log_thread_init("main", 512);
		int n = atoi(argv[3]);
		for (int i = 0; i < n; i++) { ZL_LOG(ZL_I, "%s line n=%d, kuch text taaki file bhare", argv[2], i); if (i % 20 == 0) msleep(1); }
		zl_log_flush();
		return 0;
	}
	setvbuf(stdout, NULL, _IOLBF, 0);
	signal(SIGPIPE, SIG_IGN);
	unlink(LOGF);
	setenv("ZL_LOG_SINK", "file:/tmp/zl-lt.log", 1);
	result("1 format: snprintf jaisa text", t_format());
	result("2 speed: ZL_LOG ka call chhota, ginti poori", t_speed());
	result("3 bhara ring: RT thread nahi rukta, chhoote logs gine jaate", t_burst());
	result("4 4 threads: sab lines, har thread ka order sahi", t_threads());
	result("5 zl-logd: do processes, naam/pid kernel se, rotation", t_logd());
	result("6 zl-logd nahi: stderr pe", t_fallback());
	printf("%s: %d fail\n", fails ? "FAIL" : "PASS", fails);
	return fails;
}
