/* zl-ring-bench: zl-ring latency benchmark v0 (design ../zl-ring.md "Benchmark plan").
 *
 *   zl-ring-bench [-m spin|futex|hybrid] [-r RATE_HZ] [-n COUNT] [-p PROD_CPU] [-c READER_CPU] [-f FIFO_PRIO]
 *
 * Do processes: producer (-p CPU) har sample mein ts_ns = CLOCK_MONOTONIC likhta hai, reader (-c CPU)
 * pop ke turant baad apna time leta hai. latency = pop time - ts_ns. Histogram 100 ns bins (0-1 ms),
 * uske upar sirf max. RATE 0 = jitna tez ho sake. Ek line RESULT likhta hai.
 */
#define _GNU_SOURCE
#include "zl_ring_hot.h"
#include <inttypes.h>
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <sys/wait.h>

#define BIN_NS 100
#define NBINS  10000                   /* 0 .. 1 ms */

static void pin(int cpu, int prio)
{
	if (cpu >= 0) { cpu_set_t s; CPU_ZERO(&s); CPU_SET(cpu, &s); if (sched_setaffinity(0, sizeof s, &s)) perror("affinity"); }
	if (prio > 0) { struct sched_param sp = { .sched_priority = prio }; if (sched_setscheduler(0, SCHED_FIFO, &sp)) perror("fifo"); }
}

static uint64_t pct(const uint32_t *h, uint64_t over, uint64_t n, double q)
{
	uint64_t want = (uint64_t)(q * n), acc = 0;
	for (int b = 0; b < NBINS; b++) { acc += h[b]; if (acc > want) return (uint64_t)b * BIN_NS; }
	(void)over;
	return (uint64_t)NBINS * BIN_NS;     /* 1 ms se upar */
}

int main(int argc, char **argv)
{
	setvbuf(stdout, NULL, _IOLBF, 0);
	const char *mname = "spin";
	uint32_t mode = ZL_WAIT_SPIN;
	long rate = 1000, pcpu = -1, rcpu = -1, prio = 0;
	uint64_t count = 10000;
	int o;
	while ((o = getopt(argc, argv, "m:r:n:p:c:f:")) != -1) switch (o) {
	case 'm': mname = optarg; mode = !strcmp(optarg, "futex") ? ZL_WAIT_FUTEX : !strcmp(optarg, "hybrid") ? ZL_WAIT_HYBRID : ZL_WAIT_SPIN; break;
	case 'r': rate = atol(optarg); break;
	case 'n': count = strtoull(optarg, 0, 0); break;
	case 'p': pcpu = atol(optarg); break;
	case 'c': rcpu = atol(optarg); break;
	case 'f': prio = atol(optarg); break;
	default: fprintf(stderr, "use: zl-ring-bench [-m spin|futex|hybrid] [-r HZ] [-n COUNT] [-p CPU] [-c CPU] [-f PRIO]\n"); return 2;
	}
	mlockall(MCL_CURRENT | MCL_FUTURE);

	/* clock_gettime ka apna kharcha */
	uint64_t a = zl_now_ns(), b = a;
	for (int i = 0; i < 10000; i++) b = zl_now_ns();
	uint64_t clk_ns = (b - a) / 10000;

	struct zl_ring_params p = { .name = "bench", .slot_payload = 40, .slot_count = 1024, .policy = ZL_POLICY_OVERWRITE };
	struct zl_ring *r;
	if (zl_ring_create(&p, &r)) { perror("create"); return 1; }

	/* push ka kharcha: bina reader, back-to-back */
	uint64_t pay[5] = { 0 };
	a = zl_now_ns();
	for (int i = 0; i < 100000; i++) zl_ring_push(r, pay, sizeof pay, 0, i, 0);
	uint64_t push_ns = (zl_now_ns() - a) / 100000;

	int pfd; uint32_t idx;
	struct zl_attach_opts ao = { .wait_mode = mode, .spin_ns = 20000 };
	struct zl_ring_reader *rd;
	if (zl_ring_reader_alloc(r, 0, &pfd, &idx) || zl_ring_attach(zl_ring_data_fd(r), pfd, &ao, &rd)) { perror("attach"); return 1; }
	zl_ring_reader_activate(r, idx);

	int pp[2];
	if (pipe(pp)) return 1;
	pid_t child = fork();
	if (child == 0) {                    /* reader */
		pin(rcpu, prio);
		uint32_t *hist = calloc(NBINS, sizeof *hist);
		uint64_t got = 0, over = 0, max = 0, sum = 0, pop_ns_sum = 0;
		struct zl_sample_hdr h;
		uint64_t buf[5];
		char go = 1;
		if (write(pp[1], &go, 1) < 0) {}
		for (;;) {
			uint64_t t0 = zl_now_ns();
			int k = zl_ring_pop(rd, &h, buf, sizeof buf);
			uint64_t now = zl_now_ns();
			if (k >= 0) {
				pop_ns_sum += now - t0;
				uint64_t lat = now > h.ts_ns ? now - h.ts_ns : 0;
				lat = lat > clk_ns ? lat - clk_ns : 0;
				if (lat / BIN_NS < NBINS) hist[lat / BIN_NS]++; else over++;
				if (lat > max) max = lat;
				sum += lat; got++;
				continue;
			}
			if (k != -EAGAIN) { printf("pop: %d\n", k); break; }
			int w = zl_ring_wait(rd, zl_now_ns() + 5000000000ull);
			if (w == -EPIPE) { if (zl_ring_pop(rd, &h, buf, sizeof buf) == -EAGAIN) break; else continue; }
			if (w == -ETIMEDOUT) { printf("reader: 5 s tak kuch nahi aaya\n"); break; }
		}
		uint64_t lost = rd->page->lost;
		printf("RESULT ring mode=%s rate=%ld count=%" PRIu64 " got=%" PRIu64 " lost=%" PRIu64
		       " p50=%" PRIu64 " p99=%" PRIu64 " p99.9=%" PRIu64 " max=%" PRIu64 " avg=%" PRIu64
		       " (ns) >1ms=%" PRIu64 " push_ns=%" PRIu64 " pop_ns=%" PRIu64 " clock_ns=%" PRIu64 " wakes=%" PRIu64 "\n",
		       mname, rate, count, got, lost, pct(hist, over, got, 0.50), pct(hist, over, got, 0.99),
		       pct(hist, over, got, 0.999), max, got ? sum / got : 0, over, push_ns,
		       got ? pop_ns_sum / got : 0, clk_ns, (uint64_t)rd->hdr->wakes);
		_exit(0);
	}
	char go;
	if (read(pp[0], &go, 1) != 1) return 1;
	pin(pcpu, prio);
	struct timespec next;
	clock_gettime(CLOCK_MONOTONIC, &next);
	long per = rate > 0 ? 1000000000L / rate : 0;
	for (uint64_t i = 0; i < count; i++) {
		if (per) {
			next.tv_nsec += per;
			while (next.tv_nsec >= 1000000000L) { next.tv_nsec -= 1000000000L; next.tv_sec++; }
			clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &next, NULL);
		}
		struct zl_sample_hdr *sh;
		uint64_t *pl = zl_ring_reserve(r, &sh);
		pl[0] = i;
		sh->len = 8; sh->seq = (uint32_t)i;
		sh->ts_ns = zl_now_ns();         /* commit se theek pehle: ring ka latency */
		zl_ring_commit(r);
	}
	zl_ring_close(r);
	int st;
	waitpid(child, &st, 0);
	zl_ring_detach(rd);
	zl_ring_destroy(r);
	return WIFEXITED(st) ? WEXITSTATUS(st) : 1;
}
