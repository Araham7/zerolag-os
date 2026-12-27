/* zl_audiod.c: zl-audiod (Layer 7) pehla version: mic -> gain + limiter -> speaker, 1 ms period.
 *
 *   zl-hwd /hw/mic/0 --(zl-ring, token)--> mic thread --(SPSC fifo)--> speaker thread (RT, 1 ms clock)
 *                                                                        |-> speaker (sim: DAC jaisi ghadi)
 *                                                                        '-> /audio/out (monitor ring)
 *
 * Mic thread blocking kaam karta hai (zl_stream wait, zl-hwd crash pe reconnect, token maangna).
 * Speaker thread kabhi block nahi hota: har 1 ms pe fifo se ek block leta hai. Fifo khaali = xrun:
 * chup (silence) bajta hai aur phir se prefill. Fifo bahut bhar jaaye (latency badh rahi) to purane
 * blocks chhode jaate hain. Asli phone pe speaker thread ALSA mmap ka period loop hoga.
 */
#define _GNU_SOURCE
#include "zl_hw.h"
#include "zl_cap.h"
#include "zl_ring_hot.h"
#include "zl_ring_ctl.h"
#include "zl_log.h"
#include "zl_trace.h"
#include "../../../init/zl-init/zl_service.h"
#include <errno.h>
#include <math.h>
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

#define ZL_AUDIO_F_SILENCE 0x4000    /* monitor ring: ye block chup tha (xrun / prefill) */
#define FIFO_N   64
#define HIST_US  20000               /* latency histogram 1 us buckets, 20 ms tak */
#define PERIOD_NS 1000000ull

struct blk { struct zl_sample_hdr h; struct zl_hw_pcm pcm; };

static struct {
	/* config */
	const char *hw_sock, *cap_sock, *mic, *out_sock, *status;
	double gain, limit;              /* linear */
	uint32_t prefill, max_fill;
	int cpu, fifo, no_mlock;
	/* mic -> speaker fifo (SPSC) */
	struct blk q[FIFO_N];
	_Atomic uint32_t qh, qt;
	_Atomic int q_disc;              /* mic ne reconnect kiya: agla block DISCONT */
	/* speaker thread ki ginti (status ke liye atomics) */
	_Atomic uint64_t periods, played, xruns, dropped, limited, late_ticks, silence;
	_Atomic uint32_t state;          /* 0 prefill, 1 chal raha */
	uint32_t hist[HIST_US + 1];      /* mic ke pal se speaker tak; sirf speaker thread likhta */
	uint32_t whist[HIST_US + 1];     /* speaker thread kitna der se jaaga (tick se) */
	_Atomic uint64_t wake_n, wake_max;
	_Atomic uint64_t lat_n, lat_max;
	/* mic thread */
	_Atomic uint32_t mic_state;      /* 0 judna, 1 chalu, 2 ijazat nahi, 3 zl-hwd nahi */
	_Atomic uint64_t mic_blocks, mic_reconnects, mic_opens;
	char mic_why[128];
	struct zl_ring *out;
	struct zl_ring_server *srv;
} A;

static volatile sig_atomic_t g_stop;
static void on_sig(int s) { (void)s; g_stop = 1; }
static void msleep(int ms) { struct timespec ts = { ms / 1000, (long)(ms % 1000) * 1000000L }; nanosleep(&ts, NULL); }
static uint32_t qdepth(void) { return atomic_load_explicit(&A.qh, memory_order_acquire) - atomic_load_explicit(&A.qt, memory_order_acquire); }

/* ---------------- mic thread ---------------- */
static void mic_push(const struct zl_sample_hdr *h, const void *p)
{
	uint32_t hd = atomic_load_explicit(&A.qh, memory_order_relaxed);
	if (hd - atomic_load_explicit(&A.qt, memory_order_acquire) >= FIFO_N) { A.dropped++; return; }   /* speaker ruka hua */
	struct blk *b = &A.q[hd % FIFO_N];
	b->h = *h;
	if (atomic_exchange(&A.q_disc, 0)) b->h.flags |= ZL_F_DISCONT;
	memcpy(&b->pcm, p, sizeof b->pcm);
	atomic_store_explicit(&A.qh, hd + 1, memory_order_release);
}

static void *mic_thread(void *arg)
{
	(void)arg;
	pthread_setname_np(pthread_self(), "audio-mic");
	zl_log_thread_init("audio-mic", 64);
	/* mic thread bhi RT: speaker ke CPU pe, ek priority neeche (speaker ki ghadi pehle) */
	if (A.cpu >= 0) { cpu_set_t cs; CPU_ZERO(&cs); CPU_SET(A.cpu, &cs); pthread_setaffinity_np(pthread_self(), sizeof cs, &cs); }
	if (A.fifo > 1) { struct sched_param sp = { .sched_priority = A.fifo - 1 }; pthread_setschedparam(pthread_self(), SCHED_FIFO, &sp); }
	uint32_t back = 50;
	while (!g_stop) {
		int tok = -1;
		struct zl_cap_grant g;
		char why[128] = "";
		int e = zl_cap_request(A.cap_sock, A.mic, ZL_CAP_READ | ZL_CAP_STREAM, 0, &tok, &g, why, sizeof why);
		if (e) {
			if (A.mic_state != 2) ZL_LOG(ZL_W, "%s ka token nahi mila: %s %s", A.mic, strerror(-e), why);
			A.mic_state = 2; snprintf(A.mic_why, sizeof A.mic_why, "token nahi: %s %s", strerror(-e), why);
			msleep(back); if (back < 1000) back *= 2; continue;
		}
		struct zl_stream_opts so = { .open = { .wait_mode = ZL_WAIT_FUTEX, .cap_token_fd = tok,
		                                       .expect_schema = zl_hw_schema_hash(ZL_FMT_PCM_S16_48K_1MS, "pcm") },
		                             .client_name = "zl-audiod", .retry_ms = 2000, .check_ms = 50 };
		struct zl_stream *s;
		e = zl_stream_open(A.hw_sock, A.mic, &so, &s);
		if (e) {
			close(tok);
			A.mic_state = e == -EPERM ? 2 : 3;
			snprintf(A.mic_why, sizeof A.mic_why, "%s nahi khula: %s", A.mic, strerror(-e));
			msleep(back); if (back < 1000) back *= 2; continue;
		}
		A.mic_opens++; back = 50;
		ZL_LOG(ZL_I, "%s khula (open %llu)", A.mic, (unsigned long long)A.mic_opens);
		A.mic_state = 1; A.mic_why[0] = 0;
		uint32_t rc0 = 0;
		while (!g_stop) {
			struct zl_sample_hdr h; _Alignas(16) uint8_t buf[sizeof(struct zl_hw_pcm)];
			int l = zl_stream_pop(s, &h, buf, sizeof buf);
			if (l == (int)sizeof buf) {
				struct zl_stream_stats st; zl_stream_get_stats(s, &st);
				if (st.reconnects != rc0) { rc0 = st.reconnects; A.mic_reconnects++; }
				mic_push(&h, buf); A.mic_blocks++; continue;
			}
			if (l >= 0) continue;               /* galat size: chhodo */
			if (l == -EAGAIN) {
				int w = zl_stream_wait(s, zl_now_ns() + 200000000ull);
				if (w == 0 || w == -ETIMEDOUT || w == -EINTR || w == -EAGAIN) continue;
				l = w;
			}
			/* fatal: -EPERM (ijazat gayi), -EPIPE (node band), -ENOTCONN (zl-hwd lauta nahi) */
			A.mic_state = l == -EPERM ? 2 : 3;
			snprintf(A.mic_why, sizeof A.mic_why, "mic stream band: %s", strerror(-l));
			ZL_LOG(ZL_W, "mic stream band: %s, dobara judunga", strerror(-l));
			break;
		}
		zl_stream_close(s);
		close(tok);
		A.q_disc = 1;
		if (!g_stop) msleep(100);
	}
	return NULL;
}

/* ---------------- speaker thread (RT) ---------------- */
static double cur_gain = 1.0;          /* limiter ki abhi ki gain (sirf speaker thread) */

static void process(struct zl_hw_pcm *p)
{
	int peak = 0;
	for (int k = 0; k < ZL_HW_PCM_FRAMES; k++) { int a = abs(p->s[k]); if (a > peak) peak = a; }
	double lim = A.limit * 32767.0, g = A.gain;
	if (peak && peak * g > lim) { g = lim / peak; A.limited++; }   /* turant neeche (attack 0) */
	if (g < cur_gain) cur_gain = g;
	else cur_gain = cur_gain + (g - cur_gain) * 0.05;               /* dheere upar (release ~20 ms) */
	if (cur_gain > g) cur_gain = g;
	for (int k = 0; k < ZL_HW_PCM_FRAMES; k++) {
		long v = lrint(p->s[k] * cur_gain);
		p->s[k] = (int16_t)(v > 32767 ? 32767 : v < -32768 ? -32768 : v);
	}
}

static void *spk_thread(void *arg)
{
	(void)arg;
	pthread_setname_np(pthread_self(), "audio-spk");
	zl_log_thread_init("audio-spk", 256);       /* RT loop se pehle: ring yahin banta hai */
	zl_trace_thread_init("audio-spk", 4096);    /* ZL_TRACE_DIR ho tabhi */
	if (A.cpu >= 0) { cpu_set_t cs; CPU_ZERO(&cs); CPU_SET(A.cpu, &cs); pthread_setaffinity_np(pthread_self(), sizeof cs, &cs); }
	if (A.fifo > 0) {
		struct sched_param sp = { .sched_priority = A.fifo };
		if (pthread_setschedparam(pthread_self(), SCHED_FIFO, &sp)) fprintf(stderr, "zl-audiod: SCHED_FIFO %d nahi mila\n", A.fifo);
	}
	struct timespec next; clock_gettime(CLOCK_MONOTONIC, &next);
	uint32_t oseq = 0;
	struct zl_hw_pcm silence; memset(&silence, 0, sizeof silence);
	while (!g_stop) {
		next.tv_nsec += (long)PERIOD_NS;
		if (next.tv_nsec >= 1000000000L) { next.tv_nsec -= 1000000000L; next.tv_sec++; }
		while (clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &next, NULL) == EINTR && !g_stop) {}
		uint64_t T = (uint64_t)next.tv_sec * 1000000000ull + (uint64_t)next.tv_nsec, now = zl_now_ns();
		if (now > T + PERIOD_NS) A.late_ticks++;     /* DAC hota to yahan click sunai deta */
		uint64_t wk = now > T ? (now - T) / 1000 : 0;
		A.whist[wk > HIST_US ? HIST_US : wk]++; A.wake_n++;
		if (wk > A.wake_max) A.wake_max = wk;
		A.periods++;
		ZL_TRACE_BEGIN("period");
		uint32_t d = qdepth();
		while (d > A.max_fill) { atomic_fetch_add_explicit(&A.qt, 1, memory_order_release); A.dropped++; d--; }   /* latency mat badhne do */
		if (A.state == 0) {
			if (d >= A.prefill) A.state = 1;
			else { A.silence++; zl_ring_push(A.out, &silence, sizeof silence, T, oseq++, ZL_AUDIO_F_SILENCE); ZL_TRACE_END("period"); continue; }
		}
		if (!d) {                                     /* underrun */
			A.xruns++; A.silence++; A.state = 0;
			ZL_LOG(ZL_W, "xrun %llu: fifo khaali, chup bajaya, phir prefill %u", (unsigned long long)A.xruns, A.prefill);   /* RT-safe */
			ZL_TRACE_INSTANT("xrun");
			zl_ring_push(A.out, &silence, sizeof silence, T, oseq++, ZL_AUDIO_F_SILENCE);
			ZL_TRACE_END("period");
			continue;
		}
		uint32_t t = atomic_load_explicit(&A.qt, memory_order_relaxed);
		struct blk b = A.q[t % FIFO_N];
		atomic_store_explicit(&A.qt, t + 1, memory_order_release);
		process(&b.pcm);
		/* "speaker pe baja" = ab (T). Latency = mic ke sample ke pal se speaker tak */
		uint64_t lat = T > b.h.ts_ns ? (T - b.h.ts_ns) / 1000 : 0;
		A.hist[lat > HIST_US ? HIST_US : lat]++;
		A.lat_n++;
		if (lat > A.lat_max) A.lat_max = lat;
		A.played++;
		/* monitor: ts = mic ka asli pal (taaki koi bhi poora rasta naap sake), seq = monitor ka apna */
		zl_ring_push(A.out, &b.pcm, sizeof b.pcm, b.h.ts_ns, oseq++, b.h.flags & ZL_F_DISCONT);
		ZL_TRACE_COUNTER("fifo", qdepth());
		ZL_TRACE_END("period");
	}
	return NULL;
}

static uint32_t pct_of(const uint32_t *hist, uint64_t n, double p)
{
	uint64_t want = (uint64_t)(p * (double)n), c = 0;
	if (!n) return 0;
	for (uint32_t i = 0; i <= HIST_US; i++) { c += hist[i]; if (c > want) return i; }
	return HIST_US;
}

static void write_status(void)
{
	if (!A.status) return;
	char tmp[256]; snprintf(tmp, sizeof tmp, "%s.tmp", A.status);
	FILE *f = fopen(tmp, "we"); if (!f) return;
	static const char *ms[] = { "judna", "chalu", "ijazat_nahi", "zl-hwd_nahi" };
	int on = (A.mic_state & 3) == 1;
	fprintf(f, "state %s\nmic %s%s%s\nmic_blocks %llu\nmic_opens %llu\nmic_reconnects %llu\n",
	        A.state ? "chal_raha" : "prefill", ms[A.mic_state & 3], on ? "" : " ", on ? "" : A.mic_why, (unsigned long long)A.mic_blocks,
	        (unsigned long long)A.mic_opens, (unsigned long long)A.mic_reconnects);
	fprintf(f, "periods %llu\nplayed %llu\nsilence %llu\nxruns %llu\ndropped %llu\nlimited %llu\nlate_ticks %llu\nfifo %u\nprefill %u\n",
	        (unsigned long long)A.periods, (unsigned long long)A.played, (unsigned long long)A.silence, (unsigned long long)A.xruns,
	        (unsigned long long)A.dropped, (unsigned long long)A.limited, (unsigned long long)A.late_ticks, qdepth(), A.prefill);
	fprintf(f, "latency_us p50 %u p99 %u p999 %u max %llu\n", pct_of(A.hist, A.lat_n, 0.5), pct_of(A.hist, A.lat_n, 0.99),
	        pct_of(A.hist, A.lat_n, 0.999), (unsigned long long)A.lat_max);
	fprintf(f, "wake_us p50 %u p99 %u p999 %u max %llu\n", pct_of(A.whist, A.wake_n, 0.5), pct_of(A.whist, A.wake_n, 0.99),
	        pct_of(A.whist, A.wake_n, 0.999), (unsigned long long)A.wake_max);
	fclose(f);
	rename(tmp, A.status);
}

static int usage(void)
{
	fprintf(stderr, "zl-audiod [--hw-sock P] [--cap-sock P] [--mic NODE] [--out-sock P] [--status F]\n"
	                "          [--gain-db G] [--limit 0..1] [--prefill N] [--max-fill N] [--cpu C] [--fifo PRIO] [--no-mlock]\n");
	return 2;
}

int zl_audiod_main(int argc, char **argv)
{
	memset(&A, 0, sizeof A);
	A.hw_sock = ZL_HW_SOCK; A.cap_sock = ZL_CAP_APP_SOCK; A.mic = "/hw/mic/0";
	A.out_sock = "/run/zl/audio.sock"; A.status = "/run/zl/audio";
	A.gain = 1.0; A.limit = 0.9; A.prefill = 2; A.max_fill = 0; A.cpu = -1;
	for (int i = 1; i < argc; i++) {
		const char *k = argv[i], *v = i + 1 < argc ? argv[i + 1] : NULL;
		if (!strcmp(k, "--no-mlock")) { A.no_mlock = 1; continue; }
		if (!v) return usage();
		i++;
		if (!strcmp(k, "--hw-sock")) A.hw_sock = v;
		else if (!strcmp(k, "--cap-sock")) A.cap_sock = v;
		else if (!strcmp(k, "--mic")) A.mic = v;
		else if (!strcmp(k, "--out-sock")) A.out_sock = v;
		else if (!strcmp(k, "--status")) A.status = v;
		else if (!strcmp(k, "--gain-db")) A.gain = pow(10.0, atof(v) / 20.0);
		else if (!strcmp(k, "--limit")) A.limit = atof(v);
		else if (!strcmp(k, "--prefill")) A.prefill = (uint32_t)atoi(v);
		else if (!strcmp(k, "--max-fill")) A.max_fill = (uint32_t)atoi(v);
		else if (!strcmp(k, "--cpu")) A.cpu = atoi(v);
		else if (!strcmp(k, "--fifo")) A.fifo = atoi(v);
		else return usage();
	}
	if (!A.max_fill) A.max_fill = A.prefill + 4;          /* itne se zyada bhara = latency badh rahi, purane chhodo */
	if (A.prefill < 1 || A.prefill >= FIFO_N || A.max_fill < A.prefill || A.max_fill >= FIFO_N || A.limit <= 0 || A.limit > 1) return usage();
	signal(SIGPIPE, SIG_IGN);
	struct sigaction sa = { .sa_handler = on_sig };
	sigaction(SIGTERM, &sa, NULL); sigaction(SIGINT, &sa, NULL);
	if (!A.no_mlock && mlockall(MCL_CURRENT | MCL_FUTURE)) fprintf(stderr, "zl-audiod: mlockall: %s\n", strerror(errno));

	struct zl_ring_params p = { .name = "/audio/out", .slot_payload = sizeof(struct zl_hw_pcm), .slot_count = 256,
	                            .sample_format = ZL_FMT_PCM_S16_48K_1MS, .flags = A.no_mlock ? ZL_RING_NO_MLOCK : 0,
	                            .schema_hash = zl_hw_schema_hash(ZL_FMT_PCM_S16_48K_1MS, "pcm"), .period_ns = PERIOD_NS };
	int e = zl_ring_create(&p, &A.out);
	if (e) { fprintf(stderr, "zl-audiod: ring: %s\n", strerror(-e)); return 1; }
	struct zl_ring_server_opts so = { .path = A.out_sock, .name = "zl-audiod" };
	if ((e = zl_ring_server_create(&so, &A.srv))) { fprintf(stderr, "zl-audiod: %s: %s\n", A.out_sock, strerror(-e)); return 1; }
	/* monitor bhi mic ki awaaz hai: token waale hi sunein */
	struct zl_node_policy pol = { .n_uid = 1, .uid = { getuid() } };
	zl_ring_server_add_node(A.srv, "/audio/out", A.out, 1000, &pol);

	pthread_t mt, st;
	pthread_create(&mt, NULL, mic_thread, NULL);
	pthread_create(&st, NULL, spk_thread, NULL);
	fprintf(stderr, "zl-audiod: mic %s, gain %.2f, limit %.2f, prefill %u, monitor %s /audio/out\n", A.mic, A.gain, A.limit, A.prefill, A.out_sock);
	zl_service_ready();
	int wd = zl_service_watchdog_ms();
	uint64_t next = zl_now_ns();
	while (!g_stop) {
		zl_ring_server_run_once(A.srv, 20);
		if (wd) zl_service_alive();
		if (zl_now_ns() >= next) { write_status(); next = zl_now_ns() + 500000000ull; }
	}
	pthread_join(st, NULL);
	pthread_join(mt, NULL);
	write_status();
	zl_ring_server_destroy(A.srv);
	zl_ring_destroy(A.out);
	fprintf(stderr, "zl-audiod: band (played %llu, xruns %llu)\n", (unsigned long long)A.played, (unsigned long long)A.xruns);
	return 0;
}
