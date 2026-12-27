// zl-dltest.c: ZeroLag OS ka SCHED_DEADLINE test (audio/touch jaise periodic tasks)
//
//   zl-dltest run DUR CPUS SPEC...   har SPEC ke liye ek DL thread, DUR second, miss + lateness
//   zl-dltest admit CPUS RUN_US PERIOD_US
//                                    ek jaise DL threads tab tak banao jab tak kernel mana na kare
//   zl-dltest pin CPU RD_CPUS        ek hi CPU ka mask DL ke saath (root domain se chhota) chalta hai ya nahi
//   zl-dltest hog CPUS               har CPU pe ek normal (CFS) busy loop, band hone tak
//   zl-dltest svc WORK_US [STARTUP_MS] [noready]
//   zl-dltest wd ALIVE_MS HANG_AFTER_MS  watchdog test: har ALIVE_MS "zinda hoon" (zl_service_alive),
//                                    HANG_AFTER_MS ke baad jaan bujh ke atak jaao (0 = kabhi nahi)
//                                    dummy service (zl-init ke test ke liye): pehle STARTUP_MS CPU
//                                    khaao (program ka load/taiyaari jaisa), phir zl_service_ready()
//                                    (noready = kabhi mat bhejo), phir har period WORK_US CPU khaao.
//                                    Scheduler zl-init lagata hai (DL pe sched_yield, warna 10 ms so jao)
//   zl-dltest irq DUR CPU PERIOD_US PRIO
//                                    audio driver ke IRQ thread jaisa: SCHED_FIFO thread har PERIOD_US
//                                    pe jaagta hai; kitni der se jaaga (wake latency) naapta hai
//
// SPEC = name:runtime:deadline:period:work  (sab microseconds), jaise audio:2000:10000:10000:1500
//   runtime  = kernel ka budget har period mein
//   work     = thread sach mein kitna CPU time khaata hai har job mein (runtime se kam rakho)
//
// Har period: thread jaagta hai (activation), "work" jitna CPU time ghoomta hai, phir
// sched_yield() (SCHED_DEADLINE pe matlab: is period ka kaam khatam, agle period tak so jao).
//   lateness = activation kab honi thi se kitni der baad thread sach mein chala
//   miss     = job deadline (activation + deadline) ke baad khatam hua, ya poora period chhoot gaya
//   overrun  = thread ne runtime budget se zyada maanga (kernel ka SIGXCPU, SCHED_FLAG_DL_OVERRUN)
//
// Build (static, arm64): aarch64-linux-gnu-gcc -O2 -static -pthread zl-dltest.c -o zl-dltest
#define _GNU_SOURCE
#include <errno.h>
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>
#include "zl_service.h"   // architecture/init/zl-init/ (build mein -I)

#ifndef SCHED_DEADLINE
#define SCHED_DEADLINE 6
#endif
#define ZL_FLAG_DL_OVERRUN 0x04

struct zl_sched_attr {            // kernel ka struct sched_attr (glibc mein nahi hota)
	uint32_t size, sched_policy;
	uint64_t sched_flags;
	int32_t sched_nice;
	uint32_t sched_priority;
	uint64_t sched_runtime, sched_deadline, sched_period;
	uint32_t util_min, util_max;
};

static int dl_set(uint64_t run_us, uint64_t dl_us, uint64_t per_us, uint64_t flags)
{
	struct zl_sched_attr a = {
		.size = sizeof(a), .sched_policy = SCHED_DEADLINE, .sched_flags = flags,
		.sched_runtime = run_us * 1000, .sched_deadline = dl_us * 1000,
		.sched_period = per_us * 1000,
	};
	return syscall(SYS_sched_setattr, 0, &a, 0) ? -errno : 0;
}

static int64_t now_ns(clockid_t c)
{
	struct timespec t;
	clock_gettime(c, &t);
	return (int64_t)t.tv_sec * 1000000000 + t.tv_nsec;
}

// "2-3" ya "0,2" -> cpu_set_t
static int parse_cpus(const char *s, cpu_set_t *set)
{
	CPU_ZERO(set);
	char *dup = strdup(s), *save, *tok;
	for (tok = strtok_r(dup, ",", &save); tok; tok = strtok_r(NULL, ",", &save)) {
		int a, b;
		if (sscanf(tok, "%d-%d", &a, &b) != 2) b = a = atoi(tok);
		for (int i = a; i <= b; i++) CPU_SET(i, set);
	}
	free(dup);
	return CPU_COUNT(set);
}

static atomic_long overruns;          // SIGXCPU process ko milta hai, kis thread ka pata nahi
static atomic_int stop_all;
static void on_xcpu(int s) { (void)s; atomic_fetch_add(&overruns, 1); }

#define HBUCKET_US 10
#define HBUCKETS 2000                 // 10 us ke dabbe, 20 ms tak
struct job {
	char name[32];
	uint64_t run, dl, per, work;    // us
	cpu_set_t cpus;
	pthread_barrier_t *go;
	int err, cpu_first, cpu_moves;
	long jobs, misses, skipped;
	int64_t lat_max, lat_sum, resp_max; // ns
	uint32_t hist[HBUCKETS + 1];
};

static void burn_cpu_us(uint64_t us)
{
	int64_t end = now_ns(CLOCK_THREAD_CPUTIME_ID) + (int64_t)us * 1000;
	while (now_ns(CLOCK_THREAD_CPUTIME_ID) < end && !atomic_load(&stop_all))
		;
}

static void *job_thread(void *arg)
{
	struct job *j = arg;
	if (sched_setaffinity(0, sizeof(j->cpus), &j->cpus)) { j->err = -errno; goto out; }
	sched_yield();                      // naye CPU pe pahunch jao (root domain isi se tay hota hai)
	j->err = dl_set(j->run, j->dl, j->per, ZL_FLAG_DL_OVERRUN);
out:
	pthread_barrier_wait(j->go);        // sab threads tayyar, phir ek saath shuru
	if (j->err) return NULL;

	sched_yield();                      // pehla poora period yahin se
	int64_t act = now_ns(CLOCK_MONOTONIC), per = j->per * 1000, dl = j->dl * 1000;
	int last = j->cpu_first = sched_getcpu();
	while (!atomic_load(&stop_all)) {
		int64_t wake = now_ns(CLOCK_MONOTONIC);
		while (wake >= act + per) {     // poora period chhoot gaya
			act += per; j->skipped++; j->misses++;
		}
		int64_t lat = wake - act;
		if (lat < 0) lat = 0;
		j->jobs++;
		j->lat_sum += lat;
		if (lat > j->lat_max) j->lat_max = lat;
		long b = lat / 1000 / HBUCKET_US;
		j->hist[b > HBUCKETS ? HBUCKETS : b]++;
		int c = sched_getcpu();
		if (c != last) { j->cpu_moves++; last = c; }

		burn_cpu_us(j->work);
		int64_t end = now_ns(CLOCK_MONOTONIC);
		if (end - act > j->resp_max) j->resp_max = end - act;
		if (end > act + dl) j->misses++;
		sched_yield();                  // agle period tak
		act += per;
	}
	return NULL;
}

static int64_t hist_pct(const struct job *j, double pct)
{
	long want = (long)(j->jobs * pct), n = 0;
	for (int i = 0; i <= HBUCKETS; i++) {
		n += j->hist[i];
		if (n >= want && n) return (int64_t)(i + 1) * HBUCKET_US;
	}
	return 0;
}

static int cmd_run(int argc, char **argv)
{
	if (argc < 4) return fprintf(stderr, "use: run DUR CPUS SPEC...\n"), 2;
	int dur = atoi(argv[1]), n = argc - 3;
	cpu_set_t cpus;
	parse_cpus(argv[2], &cpus);
	struct job *jobs = calloc(n, sizeof(*jobs));
	pthread_t *th = calloc(n, sizeof(*th));
	pthread_barrier_t go;
	pthread_barrier_init(&go, NULL, n + 1);

	for (int i = 0; i < n; i++) {
		struct job *j = &jobs[i];
		unsigned long long r, d, p, w;
		if (sscanf(argv[3 + i], "%31[^:]:%llu:%llu:%llu:%llu", j->name, &r, &d, &p, &w) != 5)
			return fprintf(stderr, "bad SPEC: %s\n", argv[3 + i]), 2;
		j->run = r; j->dl = d; j->per = p; j->work = w;
		j->cpus = cpus; j->go = &go;
		pthread_create(&th[i], NULL, job_thread, j);
	}
	pthread_barrier_wait(&go);
	int bad = 0;
	for (int i = 0; i < n; i++)
		if (jobs[i].err) {
			printf("!! %s: sched_setattr DEADLINE fail: %s\n", jobs[i].name, strerror(-jobs[i].err));
			bad = 1;
		}
	// sleep() SIGXCPU (overrun) aane pe jaldi laut aata hai, isliye absolute time tak ruko
	struct timespec until;
	clock_gettime(CLOCK_MONOTONIC, &until);
	until.tv_sec += dur;
	while (clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &until, NULL) == EINTR)
		;
	atomic_store(&stop_all, 1);
	for (int i = 0; i < n; i++) pthread_join(th[i], NULL);

	printf("%-8s %-17s %7s %6s %6s %9s %9s %9s %9s %5s\n", "task", "run/dl/per/work", "jobs",
	       "miss", "skip", "lat_avg", "lat_p99", "lat_max", "resp_max", "moves");
	long miss_total = 0;
	for (int i = 0; i < n; i++) {
		struct job *j = &jobs[i];
		if (j->err) continue;
		char spec[40];
		snprintf(spec, sizeof(spec), "%llu/%llu/%llu/%llu", (unsigned long long)j->run,
			 (unsigned long long)j->dl, (unsigned long long)j->per, (unsigned long long)j->work);
		printf("%-8s %-17s %7ld %6ld %6ld %9lld %9lld %9lld %9lld %5d\n", j->name, spec, j->jobs,
		       j->misses, j->skipped, (long long)(j->jobs ? j->lat_sum / j->jobs / 1000 : 0),
		       (long long)hist_pct(j, 0.99), (long long)(j->lat_max / 1000),
		       (long long)(j->resp_max / 1000), j->cpu_moves);
		miss_total += j->misses;
	}
	printf("(us; lat = activation se thread chalne tak, resp = activation se job khatam tak,"
	       " moves = CPU badla)\n");
	printf("RESULT misses=%ld overruns(SIGXCPU)=%ld\n", miss_total, atomic_load(&overruns));
	return bad;
}

// Kernel ka admission hisaab (kernel/sched/deadline.c, BW_SHIFT 20): ek task ka
// bw = (runtime << 20) / period; root domain mein sum(bw) <= cap * limit, jahan
// limit = (sched_rt_runtime_us << 20) / sched_rt_period_us aur cap = CPUs * 1024 / 1024.
static void *admit_thread(void *arg)
{
	(void)arg;
	while (!atomic_load(&stop_all)) sched_yield();   // DL pe: har period turant so jao
	return NULL;
}

struct admit_arg { cpu_set_t cpus; uint64_t run, per; int err; pthread_barrier_t b; };
static void *admit_start(void *arg)
{
	struct admit_arg *a = arg;
	if (sched_setaffinity(0, sizeof(a->cpus), &a->cpus)) a->err = -errno;
	else { sched_yield(); a->err = dl_set(a->run, a->per, a->per, 0); }
	pthread_barrier_wait(&a->b);
	if (a->err) return NULL;
	return admit_thread(NULL);
}

static int cmd_admit(int argc, char **argv)
{
	if (argc != 4) return fprintf(stderr, "use: admit CPUS RUN_US PERIOD_US\n"), 2;
	struct admit_arg a = { .run = strtoull(argv[2], 0, 0), .per = strtoull(argv[3], 0, 0) };
	int ncpu = parse_cpus(argv[1], &a.cpus);
	long rt_run = 950000, rt_per = 1000000;
	FILE *f;
	if ((f = fopen("/proc/sys/kernel/sched_rt_runtime_us", "r"))) { if (fscanf(f, "%ld", &rt_run) != 1) rt_run = 950000; fclose(f); }
	if ((f = fopen("/proc/sys/kernel/sched_rt_period_us", "r"))) { if (fscanf(f, "%ld", &rt_per) != 1) rt_per = 1000000; fclose(f); }
	uint64_t bw = (a.run << 20) / a.per, lim = ((uint64_t)rt_run << 20) / rt_per;
	uint64_t cap = lim * ncpu;          // cap_scale(lim, ncpu*1024)
	// fair_server (normal tasks ke liye kernel ka apna DL server) bhi har CPU pe bandwidth leta hai
	uint64_t fs = 0;
	for (int c = 0; c < CPU_SETSIZE; c++) {
		if (!CPU_ISSET(c, &a.cpus)) continue;
		char path[96];
		unsigned long long r = 0, p = 0;
		snprintf(path, sizeof(path), "/sys/kernel/debug/sched/fair_server/cpu%d/runtime", c);
		if ((f = fopen(path, "r"))) { if (fscanf(f, "%llu", &r) != 1) r = 0; fclose(f); }
		snprintf(path, sizeof(path), "/sys/kernel/debug/sched/fair_server/cpu%d/period", c);
		if ((f = fopen(path, "r"))) { if (fscanf(f, "%llu", &p) != 1) p = 0; fclose(f); }
		if (p) fs += (r << 20) / p;
	}
	printf("admit: cpus %s (%d), task %llu/%llu us (bw %.3f), limit %ld/%ld = %.0f%% per CPU\n",
	       argv[1], ncpu, (unsigned long long)a.run, (unsigned long long)a.per,
	       (double)a.run / a.per, rt_run, rt_per, 100.0 * rt_run / rt_per);
	printf("admit: fair_server in CPUs pe %.3f leta hai -> hisaab se %llu task milne chahiye"
	       " (fair_server ke bina %llu)\n", fs / (double)(1 << 20),
	       (unsigned long long)(cap > fs ? (cap - fs) / bw : 0), (unsigned long long)(cap / bw));

	int ok = 0, err = 0;
	for (int i = 0; i < 1000; i++) {
		pthread_t t;
		pthread_barrier_init(&a.b, NULL, 2);
		pthread_create(&t, NULL, admit_start, &a);
		pthread_barrier_wait(&a.b);
		pthread_barrier_destroy(&a.b);
		if (a.err) { err = a.err; pthread_join(t, NULL); break; }
		ok++;
	}
	printf("RESULT admitted=%d, next=%s, sum bw=%.3f of %d CPUs\n", ok,
	       err ? strerror(-err) : "-", ok * (double)a.run / a.per, ncpu);
	atomic_store(&stop_all, 1);
	usleep(100000);
	return 0;                           // exit: sab DL threads khatam, bandwidth wapas
}

struct pin_arg { int cpu; cpu_set_t rd; };
static void *pin_thread(void *arg)
{
	struct pin_arg *p = arg;
	cpu_set_t one;
	CPU_ZERO(&one); CPU_SET(p->cpu, &one);
	// 1) sirf ek CPU ka mask, phir DL
	if (sched_setaffinity(0, sizeof(one), &one)) { printf("pin: setaffinity: %s\n", strerror(errno)); return NULL; }
	sched_yield();
	int r = dl_set(1000, 10000, 10000, 0);
	printf("RESULT pin: affinity {%d} -> DL: %s\n", p->cpu, r ? strerror(-r) : "ok");
	if (!r) return NULL;
	// 2) poore root domain ka mask, DL, phir mask chhota karna
	sched_setaffinity(0, sizeof(p->rd), &p->rd);
	sched_yield();
	r = dl_set(1000, 10000, 10000, 0);
	printf("RESULT pin: affinity root domain -> DL: %s\n", r ? strerror(-r) : "ok");
	if (!r)
		printf("RESULT pin: DL ke baad affinity {%d}: %s\n", p->cpu,
		       sched_setaffinity(0, sizeof(one), &one) ? strerror(errno) : "ok");
	return NULL;
}

static int cmd_pin(int argc, char **argv)
{
	if (argc != 3) return fprintf(stderr, "use: pin CPU RD_CPUS\n"), 2;
	struct pin_arg p = { .cpu = atoi(argv[1]) };
	parse_cpus(argv[2], &p.rd);
	pthread_t t;
	pthread_create(&t, NULL, pin_thread, &p);
	pthread_join(t, NULL);
	return 0;
}

static void *hog_thread(void *arg)
{
	cpu_set_t s;
	CPU_ZERO(&s); CPU_SET((int)(intptr_t)arg, &s);
	sched_setaffinity(0, sizeof(s), &s);
	for (volatile unsigned long x = 0;; x++)
		;
	return NULL;
}

static int cmd_hog(int argc, char **argv)
{
	if (argc != 2) return fprintf(stderr, "use: hog CPUS\n"), 2;
	cpu_set_t s;
	parse_cpus(argv[1], &s);
	for (int c = 0; c < CPU_SETSIZE; c++)
		if (CPU_ISSET(c, &s)) { pthread_t t; pthread_create(&t, NULL, hog_thread, (void *)(intptr_t)c); }
	pause();
	return 0;
}

// IRQ thread jaisa FIFO thread: absolute timer pe har period jaago, der naapo.
// Linux mein SCHED_DEADLINE class SCHED_FIFO se upar hai: jab tak isi CPU pe DL task
// apna budget chala raha hai, ye FIFO thread intezaar karta hai.
static int cmd_irq(int argc, char **argv)
{
	if (argc != 5) return fprintf(stderr, "use: irq DUR CPU PERIOD_US PRIO\n"), 2;
	int dur = atoi(argv[1]), cpu = atoi(argv[2]), prio = atoi(argv[4]);
	int64_t per = strtoll(argv[3], 0, 0) * 1000;
	cpu_set_t one;
	CPU_ZERO(&one); CPU_SET(cpu, &one);
	if (sched_setaffinity(0, sizeof(one), &one)) return printf("!! irq: setaffinity %d: %s\n", cpu, strerror(errno)), 1;
	struct sched_param sp = { .sched_priority = prio };
	if (sched_setscheduler(0, SCHED_FIFO, &sp)) return printf("!! irq: SCHED_FIFO: %s\n", strerror(errno)), 1;
	static uint32_t hist[HBUCKETS + 1];
	long n = 0, over1 = 0, overper = 0;
	int64_t sum = 0, mx = 0;
	int64_t t = now_ns(CLOCK_MONOTONIC) + per, end = t + (int64_t)dur * 1000000000;
	while (t < end) {
		struct timespec ts = { t / 1000000000, t % 1000000000 };
		while (clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &ts, NULL) == EINTR)
			;
		int64_t lat = now_ns(CLOCK_MONOTONIC) - t;
		n++; sum += lat; if (lat > mx) mx = lat;
		if (lat > 1000000) over1++;
		if (lat > per) overper++;
		int b = lat / 1000 / HBUCKET_US; hist[b > HBUCKETS ? HBUCKETS : b]++;
		t += per;
		while (t < now_ns(CLOCK_MONOTONIC)) t += per;   // chhoote period chhod do
	}
	long acc = 0, p99 = 0;
	for (int b = 0; b <= HBUCKETS; b++) { acc += hist[b]; if (acc * 100 >= n * 99) { p99 = b * HBUCKET_US; break; } }
	printf("irq: cpu %d, FIFO %d, period %lld us, %d s\n", cpu, prio, (long long)(per / 1000), dur);
	printf("RESULT irq wakes=%ld lat_avg=%lld lat_p99=%ld lat_max=%lld us, >1ms=%ld, >period=%ld\n",
	       n, (long long)(n ? sum / n / 1000 : 0), p99, (long long)(mx / 1000), over1, overper);
	return 0;
}

static int cmd_svc(int argc, char **argv)
{
	if (argc < 2 || argc > 4) return fprintf(stderr, "use: svc WORK_US [STARTUP_MS] [noready]\n"), 2;
	uint64_t work = strtoull(argv[1], 0, 0);
	uint64_t startup_ms = argc > 2 ? strtoull(argv[2], 0, 0) : 0;
	signal(SIGXCPU, SIG_DFL);              // budget se zyada = kernel ka SIGXCPU, process band
	burn_cpu_us(startup_ms * 1000);        // taiyaari (load, init) jaisa kaam
	if (!(argc > 3 && !strcmp(argv[3], "noready"))) {
		int e = zl_service_ready();
		if (e) fprintf(stderr, "svc: zl_service_ready: %s\n", strerror(-e));
	}
	for (;;) {
		burn_cpu_us(work);
		zl_service_alive();                // watchdog ho to "zinda hoon" (har period, non-blocking)
		if (sched_getscheduler(0) == SCHED_DEADLINE) sched_yield();   // DL: is period ka kaam khatam
		else { struct timespec ts = { 0, 10000000 }; nanosleep(&ts, NULL); }
	}
}

static int cmd_wd(int argc, char **argv)
{
	if (argc != 3) return fprintf(stderr, "use: wd ALIVE_MS HANG_AFTER_MS\n"), 2;
	long alive = atol(argv[1]), hang = atol(argv[2]);
	struct timespec t0, t, ts = { alive / 1000, (alive % 1000) * 1000000L };
	clock_gettime(CLOCK_MONOTONIC, &t0);
	printf("wd: har %ld ms zinda hoon, watchdog %d ms, %s\n", alive, zl_service_watchdog_ms(),
	       hang ? "kuch der baad atkegi" : "kabhi nahi atkegi");
	for (;;) {
		nanosleep(&ts, NULL);
		clock_gettime(CLOCK_MONOTONIC, &t);
		long ms = (t.tv_sec - t0.tv_sec) * 1000 + (t.tv_nsec - t0.tv_nsec) / 1000000;
		if (hang && ms >= hang) {
			printf("wd: %ld ms baad jaan bujh ke atak gayi (zinda hoon band)\n", ms);
			for (;;) pause();
		}
		zl_service_alive();
	}
}

int main(int argc, char **argv)
{
	setvbuf(stdout, NULL, _IOLBF, 0);
	if (argc < 2) {
		fprintf(stderr, "use: zl-dltest run|admit|pin|hog|irq ...\n");
		return 2;
	}
	signal(SIGXCPU, on_xcpu);
	if (!strcmp(argv[1], "hog")) return cmd_hog(argc - 1, argv + 1);
	if (!strcmp(argv[1], "svc")) return cmd_svc(argc - 1, argv + 1);
	if (!strcmp(argv[1], "wd")) return cmd_wd(argc - 1, argv + 1);   // memory lock service khud (zl_service_ready)
	mlockall(MCL_CURRENT | MCL_FUTURE);
	if (!strcmp(argv[1], "run")) return cmd_run(argc - 1, argv + 1);
	if (!strcmp(argv[1], "admit")) return cmd_admit(argc - 1, argv + 1);
	if (!strcmp(argv[1], "pin")) return cmd_pin(argc - 1, argv + 1);
	if (!strcmp(argv[1], "irq")) return cmd_irq(argc - 1, argv + 1);
	fprintf(stderr, "unknown command %s\n", argv[1]);
	return 2;
}
