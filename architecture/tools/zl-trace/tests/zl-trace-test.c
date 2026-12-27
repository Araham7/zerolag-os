/* zl-trace-test: libzl-trace + zl-trace (export/stats/record) ka test. Exit code = FAIL ginti.
 * Kernel record wala test sirf tab jab tracefs ho (QEMU, root). */
#define _GNU_SOURCE
#define ZL_TRACE_NO_MAIN
#include "../zl-trace.c"
#include "zl_ring_hot.h"
#include <pthread.h>
#include <signal.h>
#include <sys/wait.h>
#include <sys/prctl.h>

static int fails;
#define CHECK(c, ...) do { if (!(c)) { printf("    FAIL: " __VA_ARGS__); printf("  (line %d)\n", __LINE__); return 1; } } while (0)
static void result(const char *name, int bad) { printf("%s %s\n", bad ? "FAIL" : "PASS", name); fails += bad; fflush(stdout); }
static void busy_us(int us) { uint64_t e = zl_now_ns() + (uint64_t)us * 1000; while (zl_now_ns() < e) {} }
static const char *DIRP = "/tmp/zl-tt";

/* ---- child: events banao (ZL_TRACE_DIR ke saath exec hota hai) ---- */
static void *thr_a(void *a) { (void)a; zl_trace_thread_init("worker-a", 4096);
	for (int i = 0; i < 1000; i++) { ZL_TRACE_BEGIN("work"); busy_us(50); ZL_TRACE_END("work"); if (i % 100 == 0) ZL_TRACE_INSTANT("tick"); ZL_TRACE_COUNTER("depth", i % 10); }
	return NULL; }
static void *thr_b(void *a) { (void)a; zl_trace_thread_init("worker-b", 4096);
	for (int i = 0; i < 500; i++) { ZL_TRACE_BEGIN("other"); busy_us(20); ZL_TRACE_END("other"); usleep(200); }
	return NULL; }
static void *thr_flood(void *a) { (void)a; zl_trace_thread_init("flood", 64);
	for (int i = 0; i < 10000; i++) ZL_TRACE_INSTANT("flood");
	usleep(30000); ZL_TRACE_INSTANT("flood-end");
	return NULL; }
/* ring push/pop hook: ek producer thread, ek reader thread; NO_TRACE ring trace mein nahi aana chahiye */
static struct zl_ring *tr_ring, *tr_quiet; static struct zl_ring_reader *tr_rd;
static void *thr_prod(void *a) { (void)a; zl_trace_thread_init("prod", 4096);
	for (uint32_t i = 0; i < 500; i++) { zl_ring_push(tr_ring, &i, sizeof i, zl_now_ns(), i, 0); zl_ring_push(tr_quiet, &i, sizeof i, zl_now_ns(), i, 0); usleep(200); }
	return NULL; }
static void *thr_cons(void *a) { (void)a; zl_trace_thread_init("cons", 4096);
	int got = 0; uint64_t end = zl_now_ns() + 3000000000ull;
	while (got < 500 && zl_now_ns() < end) { struct zl_sample_hdr h; uint32_t v; if (zl_ring_pop(tr_rd, &h, &v, sizeof v) == (int)sizeof v) got++; else usleep(50); }
	return NULL; }
static int child_rings(void)
{
	struct zl_ring_params p = { .name = "tt-ring", .slot_payload = 4, .slot_count = 1024, .flags = ZL_RING_NO_MLOCK };
	struct zl_ring_params q = { .name = "tt-quiet", .slot_payload = 4, .slot_count = 1024, .flags = ZL_RING_NO_MLOCK | ZL_RING_NO_TRACE };
	if (zl_ring_create(&p, &tr_ring) || zl_ring_create(&q, &tr_quiet)) return 1;
	int pfd; uint32_t idx; if (zl_ring_reader_alloc(tr_ring, 0, &pfd, &idx)) return 1;
	struct zl_attach_opts ao = { .wait_mode = ZL_WAIT_SPIN };
	if (zl_ring_attach(zl_ring_data_fd(tr_ring), pfd, &ao, &tr_rd)) return 1;
	zl_ring_reader_activate(tr_ring, idx);
	pthread_t a, b; pthread_create(&b, NULL, thr_cons, NULL); pthread_create(&a, NULL, thr_prod, NULL);
	pthread_join(a, NULL); pthread_join(b, NULL);
	return 0;
}
static int child(const char *what)
{
	(void)what;
	if (!strcmp(what, "events")) {
		pthread_t a, b; pthread_create(&a, NULL, thr_a, NULL); pthread_create(&b, NULL, thr_b, NULL);
		pthread_join(a, NULL); pthread_join(b, NULL);
	} else if (!strcmp(what, "rings")) { if (child_rings()) return 1;
	} else if (!strcmp(what, "flood")) { pthread_t f; pthread_create(&f, NULL, thr_flood, NULL); pthread_join(f, NULL); }
	else if (!strcmp(what, "speed")) {
		zl_trace_thread_init("speed", 4096);
		uint64_t t = 0;
		for (int b = 0; b < 200; b++) {          /* 1000 ke batch, beech mein flusher ko samay */
			uint64_t t0 = zl_now_ns();
			for (int i = 0; i < 1000; i++) ZL_TRACE_INSTANT("s");
			t += zl_now_ns() - t0;
			usleep(2000);
		}
		printf("%s %.0f\n", zl_trace_on ? "on" : "off", (double)t / 200000);
	}
	zl_trace_flush();
	return 0;
}
static int run_child(const char *what, int traced, char *outbuf, size_t cap)
{
	int pp[2]; if (pipe(pp)) return -1;
	pid_t p = fork();
	if (!p) {
		dup2(pp[1], 1);
		if (traced) setenv("ZL_TRACE_DIR", DIRP, 1); else unsetenv("ZL_TRACE_DIR");
		execl("/proc/self/exe", "zt-child", "--child", what, (char *)NULL); _exit(99);
	}
	close(pp[1]);
	size_t o = 0; ssize_t r; while (outbuf && (r = read(pp[0], outbuf + o, cap - 1 - o)) > 0) o += (size_t)r;
	if (outbuf) outbuf[o] = 0;
	close(pp[0]);
	int st; waitpid(p, &st, 0);
	return WIFEXITED(st) ? WEXITSTATUS(st) : -1;
}
static void drop_names(void) { for (int i = 0; i < nF; i++) for (int k = 0; k < 256; k++) { free(F[i].names[k]); F[i].names[k] = NULL; } }
static void reset(void) { drop_names(); nF = 0; nE = 0; nK = 0; char c[64]; snprintf(c, sizeof c, "rm -rf %s", DIRP); (void)!system(c); }

static int count_type(const char *name, int type) { size_t n = 0; for (size_t i = 0; i < nE; i++) if (E[i].type == type && !strcmp(ename(&E[i]), name)) n++; return (int)n; }

static int t_off(void)
{
	reset();
	char out[128]; CHECK(run_child("speed", 0, out, sizeof out) == 0, "child\n");
	DIR *d = opendir(DIRP);
	printf("    ZL_TRACE_DIR ke bina: %s, folder %s\n", out[0] ? strtok(out, "\n") : "?", d ? "bana (galat)" : "nahi bana");
	if (d) closedir(d);
	CHECK(!d && !strncmp(out, "off", 3), "tracing band hona chahiye\n");
	return 0;
}

static int t_events(void)
{
	reset();
	CHECK(run_child("events", 1, NULL, 0) == 0, "child\n");
	load_dir(DIRP);
	CHECK(nF == 1, "ek .ztr file chahiye (%d)\n", nF);
	int bw = count_type("work", ZL_TR_BEGIN), ew = count_type("work", ZL_TR_END), bo = count_type("other", ZL_TR_BEGIN);
	int ti = count_type("tick", ZL_TR_INSTANT), dc = count_type("depth", ZL_TR_COUNTER);
	int names_ok = F[0].nth >= 2 && (!strcmp(F[0].th[0].name, "worker-a") || !strcmp(F[0].th[1].name, "worker-a"));
	printf("    1 file (%s), work B/E %d/%d, other %d, tick %d, depth %d, threads %d (worker-a/b %s)\n", F[0].comm, bw, ew, bo, ti, dc, F[0].nth, names_ok ? "haan" : "nahi");
	CHECK(bw == 1000 && ew == 1000 && bo == 500 && ti == 10 && dc == 1000 && names_ok && F[0].dropped == 0, "events\n");
	/* stats: work ~50 us */
	printf("    stats:\n");
	fflush(stdout);
	drop_names(); nF = 0; nE = 0; cmd_stats(DIRP);
	return 0;
}

static int t_rings(void)
{
	reset();
	CHECK(run_child("rings", 1, NULL, 0) == 0, "child\n");
	load_dir(DIRP);
	int pu = count_type("ring tt-ring", ZL_TR_RING_PUSH), po = count_type("ring tt-ring", ZL_TR_RING_POP);
	int qu = count_type("ring tt-quiet", ZL_TR_RING_PUSH), own = count_type("ring zl-trace", ZL_TR_RING_PUSH) + count_type("ring zl-trace", ZL_TR_RING_POP);
	/* har pop ka seq kisi push se mile */
	int matched = 0;
	for (size_t i = 0; i < nE; i++) if (E[i].type == ZL_TR_RING_POP)
		for (size_t j = 0; j < nE; j++) if (E[j].type == ZL_TR_RING_PUSH && E[j].v == E[i].v && E[j].ts <= E[i].ts) { matched++; break; }
	char out[256]; snprintf(out, sizeof out, "%s/rings.json", DIRP);
	drop_names(); nF = 0; nE = 0; cmd_export(DIRP, out);
	FILE *f = fopen(out, "r"); int fs = 0, ff = 0; char l[1024];
	while (f && fgets(l, sizeof l, f)) { if (strstr(l, "\"ph\":\"s\"")) fs++; if (strstr(l, "\"ph\":\"f\"")) ff++; }
	if (f) fclose(f);
	printf("    tt-ring: push %d, pop %d, seq mile %d; NO_TRACE ring %d events, zl-trace ke apne ring %d; export mein flow start %d, end %d\n", pu, po, matched, qu, own, fs, ff);
	printf("    stats:\n"); fflush(stdout);
	drop_names(); nF = 0; nE = 0; cmd_stats(DIRP);
	CHECK(pu == 500 && po == 500 && matched == 500 && qu == 0 && own == 0 && fs == 500 && ff == 500, "ring trace\n");
	return 0;
}

static int t_export(void)
{
	drop_names(); nF = 0; nE = 0;
	char j[256]; snprintf(j, sizeof j, "%s/trace.json", DIRP);
	CHECK(cmd_export(DIRP, j) == 0, "export\n");
	FILE *f = fopen(j, "r"); CHECK(f, "json\n");
	int c, depth = 0, maxd = 0, bad = 0; long nb = 0; char prev[8] = "";
	size_t len = 0;
	while ((c = fgetc(f)) != EOF) {
		len++;
		if (c == '{' || c == '[') { depth++; if (depth > maxd) maxd = depth; } else if (c == '}' || c == ']') { depth--; if (depth < 0) bad = 1; }
		memmove(prev, prev + 1, 6); prev[6] = (char)c; prev[7] = 0;
		if (!strcmp(prev, "\"ph\":\"B")) nb++;
	}
	fclose(f);
	printf("    trace.json: %zu bytes, brackets %s, B events %ld (work 1000 + other 500)\n", len, !bad && !depth ? "sahi" : "galat", nb);
	CHECK(!bad && depth == 0 && nb == 1500, "json\n");
	return 0;
}

static int t_flood(void)
{
	reset();
	CHECK(run_child("flood", 1, NULL, 0) == 0, "child\n");
	load_dir(DIRP);
	int got = count_type("flood", ZL_TR_INSTANT);
	printf("    64-slot ring, 10000 events tez: %d likhe + %llu chhoote ('D' record) = %llu\n", got, (unsigned long long)F[0].dropped, (unsigned long long)(got + F[0].dropped));
	CHECK(F[0].dropped > 0 && got + F[0].dropped == 10000, "flood\n");
	return 0;
}

static int t_speed(void)
{
	reset();
	char on[64] = "", off[64] = "";
	run_child("speed", 1, on, sizeof on); run_child("speed", 0, off, sizeof off);
	double non = 0, noff = 0; sscanf(on, "on %lf", &non); sscanf(off, "off %lf", &noff);
	printf("    ZL_TRACE_INSTANT: chalu %.0f ns/event, band %.1f ns/event\n", non, noff);
	CHECK(non > 0 && non < 2000 && noff < 50, "speed\n");
	return 0;
}

static int t_kernel_parse(void)
{
	reset(); mkdir(DIRP, 0755);
	char p[256]; snprintf(p, sizeof p, "%s/kernel.txt", DIRP);
	FILE *f = fopen(p, "w");
	fputs("# tracer: nop\n"
	      "          <idle>-0       [002] d..2.   100.000100: sched_switch: prev_comm=swapper/2 prev_pid=0 prev_prio=120 prev_state=R ==> next_comm=zl-audiod next_pid=315 next_prio=19\n"
	      "       zl-audiod-315     [002] d.h1.   100.000150: irq_handler_entry: irq=11 name=virtio0\n"
	      "       zl-audiod-315     [002] d.h1.   100.000160: irq_handler_exit: irq=11 ret=handled\n"
	      "       zl-audiod-315     [002] d..2.   100.000400: sched_switch: prev_comm=zl-audiod prev_pid=315 prev_prio=19 prev_state=S ==> next_comm=swapper/2 next_pid=0 next_prio=120\n"
	      "          <idle>-0       [003] dNh2.   100.000500: sched_wakeup: comm=kworker/3:1 pid=44 prio=120 target_cpu=003\n", f);
	fclose(f);
	load_kernel(p);
	int ok = nK == 5 && K[0].kind == 1 && K[0].cpu == 2 && !strcmp(K[0].comm, "zl-audiod") && K[0].ts == 100000100000ull && K[1].kind == 2 && K[1].irq == 11 && K[4].kind == 4 && K[4].pid == 44;
	char j[256]; snprintf(j, sizeof j, "%s/k.json", DIRP);
	nK = 0; cmd_export(DIRP, j);
	FILE *jf = fopen(j, "r"); char b[8192] = ""; size_t n = jf ? fread(b, 1, sizeof b - 1, jf) : 0; b[n] = 0; if (jf) fclose(jf);
	int xok = strstr(b, "\"ph\":\"X\",\"pid\":0,\"tid\":1002,\"ts\":100000100.000,\"dur\":300.000,\"name\":\"zl-audiod\"") != NULL;
	printf("    kernel.txt padha: %zu events (switch, irq, wakeup) %s; JSON mein CPU 2 pe zl-audiod ka 300 us slice %s\n", (size_t)5, ok ? "sahi" : "galat", xok ? "haan" : "nahi");
	CHECK(ok && xok, "kernel parse\n");
	return 0;
}

static int t_kernel_record(void)
{
	reset(); mkdir(DIRP, 0755);
	pid_t c = fork();
	if (!c) { setenv("ZL_TRACE_DIR", DIRP, 1); execl("/proc/self/exe", "zt-child", "--child", "events", (char *)NULL); _exit(99); }
	int r = cmd_record(DIRP, 1.0, NULL);
	waitpid(c, NULL, 0);
	CHECK(r == 0, "record\n");
	drop_names(); nF = 0; nE = 0; nK = 0;
	load_dir(DIRP); char p[256]; snprintf(p, sizeof p, "%s/kernel.txt", DIRP); load_kernel(p);
	uint64_t umin = ~0ull, umax = 0, kmin = ~0ull, kmax = 0; int sw_child = 0;
	uint32_t tids[8]; int nt = 0;
	for (size_t i = 0; i < nE; i++) {
		if (E[i].ts < umin) umin = E[i].ts;
		if (E[i].ts > umax) umax = E[i].ts;
		int seen = 0; for (int k = 0; k < nt; k++) if (tids[k] == E[i].tid) seen = 1;
		if (!seen && nt < 8) tids[nt++] = E[i].tid;
	}
	for (size_t i = 0; i < nK; i++) {
		if (K[i].ts < kmin) kmin = K[i].ts;
		if (K[i].ts > kmax) kmax = K[i].ts;
		if (K[i].kind == 1) for (int k = 0; k < nt; k++) if ((uint32_t)K[i].pid == tids[k]) sw_child++;   /* kernel ne inhi threads ko chalaya */
	}
	int overlap = nE && nK && umin < kmax && kmin < umax;
	printf("    kernel %zu events, user %zu events; dono ek hi ghadi pe (samay overlap): %s; kernel ne worker threads pe %d switches dekhe\n", nK, nE, overlap ? "haan" : "nahi", sw_child);
	CHECK(nK > 100 && overlap && sw_child > 0, "kernel record\n");
	return 0;
}

int main(int argc, char **argv)
{
	if (argc >= 3 && !strcmp(argv[1], "--child")) return child(argv[2]);   /* naam: constructor se pehle set nahi ho sakta, isliye exec ka argv0 "zt-child" */
	setvbuf(stdout, NULL, _IOLBF, 0);
	result("1 ZL_TRACE_DIR ke bina: tracing band, file nahi", t_off());
	result("2 events: 2 threads, BEGIN/END/INSTANT/COUNTER, thread naam, stats", t_events());
	result("3 export: Perfetto JSON", t_export());
	result("4 bhara ring: chhoote events gine jaate", t_flood());
	result("5 speed: chalu ek event, band sirf check", t_speed());
	result("6 kernel.txt padhna aur CPU slices", t_kernel_parse());
	int have = geteuid() == 0 && (!access("/sys/kernel/tracing/trace", F_OK) || !access("/sys/kernel/debug/tracing/trace", F_OK));
	if (have) result("7 kernel record + user events ek timeline pe", t_kernel_record());
	else printf("SKIP 7 kernel record (tracefs nahi)\n");
	result("8 zl-ring push/pop: har sample ka event, flow, NO_TRACE ring nahi, push -> pop latency", t_rings());
	reset();
	printf("%s: %d fail\n", fails ? "FAIL" : "PASS", fails);
	return fails;
}
