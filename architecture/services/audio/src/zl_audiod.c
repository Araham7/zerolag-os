/* zl_audiod.c: zl-audiod (Layer 7): mic + apps -> mix -> limiter -> speaker, 1 ms period.
 *
 *   zl-hwd /hw/mic/0 --(zl-ring, token)--> mic thread --(SPSC fifo)--> speaker thread (RT, 1 ms clock)
 *   app (libzl-audio) --(app ka apna zl-ring)-------------------------->   mix + limiter
 *                                                                        |-> speaker (sim: DAC jaisi ghadi)
 *                                                                        '-> /audio/out (monitor ring)
 *
 * Apps: play thread /run/zl/audio-play.sock pe app ke ring ke fds leta hai aur zl_ring_attach karta hai
 * (seals aur header jaanch ke). Speaker thread har period har app ke ring se ek block pop karta hai
 * (non-blocking). App slot ki halat: 0 khaali, 1 chal raha, 2 app gaya (jo bacha hai baja do), 3 speaker
 * thread ne chhod diya (play thread saaf kare). Speaker thread kabhi lock nahi leta.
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
#include "zl_admit.h"
#include "../../../init/zl-init/zl_service.h"
#include <errno.h>
#include <math.h>
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <poll.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#define ZL_AUDIO_F_SILENCE 0x4000    /* monitor ring: ye block chup tha (xrun / prefill) */
#define FIFO_N   64
#define HIST_US  20000               /* latency histogram 1 us buckets, 20 ms tak */
#define PERIOD_NS 1000000ull

#define MAX_APPS 8                   /* = ZL_AUDIO_MAX_APPS */

struct blk { struct zl_sample_hdr h; struct zl_hw_pcm pcm; };

struct app {
	_Atomic int st;                  /* 0 khaali, 1 chal raha, 2 app gaya: bacha bajao, 3 chhoda: saaf karo */
	struct zl_ring_reader *rd;
	int fd, playing;                 /* playing: sirf speaker thread (0 = prefill) */
	uint32_t id;
	char name[48];
	_Atomic uint64_t played, underruns, bad;
	_Atomic uint32_t queued;
	_Atomic float gain;              /* app ka volume (linear); play thread likhta, speaker thread padhta */
	float cur;                       /* sirf speaker thread: abhi ka gain (ek block mein dheere badalta, click nahi) */
	float db;                        /* status ke liye */
	int ch;                          /* 1 mono, 2 stereo */
};

static struct {
	/* config */
	const char *hw_sock, *cap_sock, *mic, *out_sock, *status, *play_sock;
	int no_mic;                      /* --mic none: sirf apps */
	int ch;                          /* speaker/monitor channels: 1 mono (default), 2 stereo */
	const char *admit_sock;
	uint32_t admit_rt;               /* >0: speaker thread ka contract zl-admitd se (runtime_us / 1000 us) */
	int admit_fd, rt_cpu, mic_admit_fd;
	char mic_rt_desc[256];
	_Atomic int rt_ready;
	char rt_desc[256];
	uint32_t app_prefill;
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
	/* apps */
	struct app app[MAX_APPS];
	_Atomic uint64_t apps_total, apps_refused, out_silent, mixed;
	uint32_t next_id;
	int play_lfd;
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
	while (!atomic_load(&A.rt_ready) && !g_stop) msleep(5);    /* speaker thread ka CPU tay ho jaaye */
	/* mic thread bhi RT kaam hai: speaker ko contract mila to iska bhi chhota contract (threaded RT cgroups mein
	   ye alag thread hai, warna housekeeping pe reh jaata); nahi to speaker ke CPU pe, ek priority neeche */
	struct zl_admit_rt ro = { .sock = A.admit_sock, .name = "zl-audiod.mic", .cls = ZL_CLASS_FIRM,
	                          .runtime_us = A.admit_fd >= 0 ? 100 : 0, .period_us = 1000, .cpu = A.rt_cpu, .fifo = A.fifo > 1 ? A.fifo - 1 : 0 };
	int mcpu;
	A.mic_admit_fd = zl_admit_rt_thread(&ro, A.mic_rt_desc, sizeof A.mic_rt_desc, &mcpu);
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

/* acc = mic * gain + saari apps (float, isliye jod pe overflow nahi). Limiter poore mix pe. */
/* acc: andar hamesha stereo (L R interleaved, 96). Mono output (--channels 1) = (L + R) / 2.
 * Limiter output pe (jo bajega usi ka peak). out: ch * 48 samples. */
static void limit_out(const float *acc, int16_t *out)
{
	float m[2 * ZL_HW_PCM_FRAMES]; int n = A.ch * ZL_HW_PCM_FRAMES;
	if (A.ch == 2) memcpy(m, acc, sizeof m);
	else for (int k = 0; k < ZL_HW_PCM_FRAMES; k++) m[k] = (acc[2 * k] + acc[2 * k + 1]) * 0.5f;
	float peak = 0;
	for (int k = 0; k < n; k++) { float a = fabsf(m[k]); if (a > peak) peak = a; }
	double lim = A.limit * 32767.0, g = 1.0;
	if (peak > lim) { g = lim / peak; A.limited++; }               /* turant neeche (attack 0) */
	if (g < cur_gain) cur_gain = g;
	else cur_gain = cur_gain + (g - cur_gain) * 0.05;               /* dheere upar (release ~20 ms) */
	if (cur_gain > g) cur_gain = g;
	for (int k = 0; k < n; k++) {
		long v = lrint(m[k] * cur_gain);
		out[k] = (int16_t)(v > 32767 ? 32767 : v < -32768 ? -32768 : v);
	}
}

/* har app se ek block (speaker thread, non-blocking). Kitni apps ne kuch diya. */
static int mix_apps(float *acc)
{
	int n = 0;
	for (int i = 0; i < MAX_APPS; i++) {
		struct app *a = &A.app[i];
		int st = atomic_load_explicit(&a->st, memory_order_acquire);
		if (st != 1 && st != 2) continue;
		struct zl_ring_stats rs; zl_ring_stats_get(a->rd, &rs);
		uint32_t q = (uint32_t)(rs.head - rs.tail);
		a->queued = q;
		if (st == 1 && !a->playing) {                      /* app ka prefill: jitter ke liye thoda jama ho */
			if (q < A.app_prefill) continue;
			a->playing = 1;
		}
		struct zl_sample_hdr h; struct zl_hw_pcm2 pcm;
		int l = zl_ring_pop(a->rd, &h, &pcm, sizeof pcm);
		int want = a->ch == 2 ? (int)sizeof(struct zl_hw_pcm2) : (int)sizeof(struct zl_hw_pcm);
		if (l == want) {
			float g1 = atomic_load_explicit(&a->gain, memory_order_relaxed), g0 = a->cur, dg = (g1 - g0) / ZL_HW_PCM_FRAMES;
			for (int k = 0; k < ZL_HW_PCM_FRAMES; k++) {
				float g = g0 + dg * (float)(k + 1);                      /* 1 ms ki ramp */
				if (a->ch == 2) { acc[2 * k] += pcm.s[2 * k] * g; acc[2 * k + 1] += pcm.s[2 * k + 1] * g; }
				else { float v = pcm.s[k] * g; acc[2 * k] += v; acc[2 * k + 1] += v; }   /* mono: dono mein */
			}
			a->cur = g1;
			a->played++; n++;
			continue;
		}
		if (l == -EAGAIN && st == 1) {                     /* app waqt pe nahi likh paayi */
			a->underruns++; a->playing = 0;
			ZL_TRACE_INSTANT("app_underrun");
			continue;
		}
		if (l != -EAGAIN) a->bad++;                        /* galat size / toota ring: app ko chhodo */
		(void)want;
		a->playing = 0;
		atomic_store_explicit(&a->st, 3, memory_order_release);   /* app gaya aur ring khaali, ya ring kharab */
	}
	return n;
}

static void *spk_thread(void *arg)
{
	(void)arg;
	pthread_setname_np(pthread_self(), "audio-spk");
	zl_log_thread_init("audio-spk", 256);       /* RT loop se pehle: ring yahin banta hai */
	zl_trace_thread_init("audio-spk", 4096);    /* ZL_TRACE_DIR ho tabhi */
	/* RT: pehle zl-admitd se contract (SCHED_DEADLINE), warna --cpu/--fifo */
	struct zl_admit_rt ro = { .sock = A.admit_sock, .name = "zl-audiod.speaker", .cls = ZL_CLASS_HARD,
	                          .runtime_us = A.admit_rt, .period_us = 1000, .cpu = A.cpu, .fifo = A.fifo };
	A.admit_fd = zl_admit_rt_thread(&ro, A.rt_desc, sizeof A.rt_desc, &A.rt_cpu);
	ZL_LOG(A.admit_rt && A.admit_fd < 0 ? ZL_W : ZL_I, "speaker thread: %s", A.rt_desc);
	atomic_store(&A.rt_ready, 1);
	struct timespec next; clock_gettime(CLOCK_MONOTONIC, &next);
	uint32_t oseq = 0;
	struct zl_hw_pcm2 silence; memset(&silence, 0, sizeof silence);
	const uint16_t osz = (uint16_t)(A.ch * ZL_HW_PCM_FRAMES * sizeof(int16_t));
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
		float acc[2 * ZL_HW_PCM_FRAMES]; memset(acc, 0, sizeof acc);    /* andar hamesha stereo */
		int have_mic = 0; struct blk b;
		if (!A.no_mic) {
			uint32_t d = qdepth();
			while (d > A.max_fill) { atomic_fetch_add_explicit(&A.qt, 1, memory_order_release); A.dropped++; d--; }   /* latency mat badhne do */
			if (A.state == 0 && d >= A.prefill) A.state = 1;
			if (A.state == 0) A.silence++;
			else if (!d) {                                /* underrun */
				A.xruns++; A.silence++; A.state = 0;
				ZL_LOG(ZL_W, "xrun %llu: fifo khaali, chup bajaya, phir prefill %u", (unsigned long long)A.xruns, A.prefill);   /* RT-safe */
				ZL_TRACE_INSTANT("xrun");
			} else {
				uint32_t t = atomic_load_explicit(&A.qt, memory_order_relaxed);
				b = A.q[t % FIFO_N];
				atomic_store_explicit(&A.qt, t + 1, memory_order_release);
				have_mic = 1;
				for (int k = 0; k < ZL_HW_PCM_FRAMES; k++) acc[2 * k] = acc[2 * k + 1] = (float)(b.pcm.s[k] * A.gain);   /* mic mono: dono mein */
				/* "speaker pe baja" = ab (T). Latency = mic ke sample ke pal se speaker tak */
				uint64_t lat = T > b.h.ts_ns ? (T - b.h.ts_ns) / 1000 : 0;
				A.hist[lat > HIST_US ? HIST_US : lat]++;
				A.lat_n++;
				if (lat > A.lat_max) A.lat_max = lat;
				A.played++;
			}
		}
		int napps = mix_apps(acc);
		if (napps) A.mixed++;
		if (!have_mic && !napps) {                        /* koi awaaz nahi: chup */
			A.out_silent++;
			zl_ring_push(A.out, &silence, osz, T, oseq++, ZL_AUDIO_F_SILENCE);
		} else {
			struct zl_hw_pcm2 o; limit_out(acc, o.s);
			/* monitor: ts = mic ka asli pal (taaki koi bhi poora rasta naap sake), seq = monitor ka apna */
			zl_ring_push(A.out, &o, osz, have_mic ? b.h.ts_ns : T, oseq++, have_mic ? (b.h.flags & ZL_F_DISCONT) : 0);
		}
		ZL_TRACE_COUNTER("fifo", qdepth());
	}
	return NULL;
}

/* ---------------- play thread: apps ko jodna aur saaf karna ---------------- */
static void app_free(struct app *a)
{
	zl_ring_detach(a->rd); a->rd = NULL;
	if (a->fd >= 0) close(a->fd);
	a->fd = -1; a->playing = 0;
	ZL_LOG(ZL_I, "app %u (%s) hata: played %llu, underruns %llu", a->id, a->name,
	       (unsigned long long)a->played, (unsigned long long)a->underruns);
	atomic_store_explicit(&a->st, 0, memory_order_release);
}

static void set_volume(struct app *a, float db)
{
	if (db > 12) db = 12;
	a->db = db;
	atomic_store(&a->gain, db <= -96 ? 0.0f : powf(10.0f, db / 20.0f));
	ZL_LOG(ZL_I, "app %u (%s) volume %.1f dB", a->id, a->name, (double)db);
}

static void play_accept(void)
{
	int c = accept4(A.play_lfd, NULL, NULL, SOCK_CLOEXEC);
	if (c < 0) return;
	struct ucred cr; socklen_t cl = sizeof cr;
	char r[160];
	int fds[2] = { -1, -1 }, nfd = 0;
	if (getsockopt(c, SOL_SOCKET, SO_PEERCRED, &cr, &cl) || (cr.uid != getuid() && cr.uid != 0)) {
		snprintf(r, sizeof r, "ERR why=bad reason=uid"); goto refuse;
	}
	struct pollfd pf = { c, POLLIN, 0 };
	if (poll(&pf, 1, 500) <= 0) { close(c); return; }
	char m[128]; char cb[CMSG_SPACE(4 * sizeof(int))];
	struct iovec iov = { m, sizeof m - 1 };
	struct msghdr mh = { .msg_iov = &iov, .msg_iovlen = 1, .msg_control = cb, .msg_controllen = sizeof cb };
	ssize_t n = recvmsg(c, &mh, MSG_CMSG_CLOEXEC | MSG_DONTWAIT);
	for (struct cmsghdr *cm = n > 0 ? CMSG_FIRSTHDR(&mh) : NULL; cm; cm = CMSG_NXTHDR(&mh, cm))
		if (cm->cmsg_level == SOL_SOCKET && cm->cmsg_type == SCM_RIGHTS) {
			int k = (int)((cm->cmsg_len - CMSG_LEN(0)) / sizeof(int));
			int *in = (int *)CMSG_DATA(cm);
			for (int j = 0; j < k; j++) { if (nfd < 2) fds[nfd++] = in[j]; else close(in[j]); }
		}
	if (n > 0 && !nfd && !strncmp(m, "VOLUME", 6)) {      /* controller: VOLUME id=N db=X (bina fds) */
		m[n] = 0;
		const char *iv = strstr(m, "id="), *dv = strstr(m, "db=");
		uint32_t id = iv ? (uint32_t)strtoul(iv + 3, NULL, 10) : 0; int done = 0;
		for (int i = 0; i < MAX_APPS && iv && dv; i++)
			if (atomic_load(&A.app[i].st) == 1 && A.app[i].id == id) { set_volume(&A.app[i], (float)atof(dv + 3)); done = 1; }
		if (done) snprintf(r, sizeof r, "OK"); else snprintf(r, sizeof r, "ERR why=bad reason=app_%u_nahi", id);
		send(c, r, strlen(r), MSG_NOSIGNAL); close(c); return;
	}
	if (n <= 0 || nfd != 2 || (mh.msg_flags & (MSG_CTRUNC | MSG_TRUNC))) { snprintf(r, sizeof r, "ERR why=bad reason=PLAY_+_2_fds_chahiye"); goto refuse; }
	m[n] = 0;
	if (strncmp(m, "PLAY", 4)) { snprintf(r, sizeof r, "ERR why=bad reason=PLAY_chahiye"); goto refuse; }
	struct app *a = NULL;
	for (int i = 0; i < MAX_APPS; i++) if (!atomic_load(&A.app[i].st)) { a = &A.app[i]; break; }
	if (!a) { A.apps_refused++; snprintf(r, sizeof r, "ERR why=full reason=%d_apps_pehle_se", MAX_APPS); goto refuse; }
	struct zl_attach_opts o = { .wait_mode = ZL_WAIT_FUTEX };
	struct zl_ring_reader *rd;
	int e = zl_ring_attach(fds[0], fds[1], &o, &rd);      /* seals, header jaanchta hai; fds dup */
	if (e) { snprintf(r, sizeof r, "ERR why=bad reason=ring_%s", strerror(-e)); goto refuse; }
	/* format: mono ya stereo PCM, schema bhi usi ka */
	uint32_t fmt = rd->hdr->sample_format; uint64_t sch = rd->hdr->schema_hash;
	int ch = fmt == ZL_FMT_PCM_S16_48K_1MS && sch == zl_hw_schema_hash(ZL_FMT_PCM_S16_48K_1MS, "pcm") ? 1
	       : fmt == ZL_FMT_PCM_S16_48K_1MS_STEREO && sch == zl_hw_schema_hash(ZL_FMT_PCM_S16_48K_1MS_STEREO, "pcm") ? 2 : 0;
	if (!ch) { zl_ring_detach(rd); snprintf(r, sizeof r, "ERR why=bad reason=ring_Operation_not_supported_(mono/stereo_pcm_chahiye)"); goto refuse; }
	close(fds[0]); close(fds[1]);
	const char *nm = strstr(m, "name=");
	snprintf(a->name, sizeof a->name, "%s", nm ? nm + 5 : "app");
	a->name[strcspn(a->name, " \n")] = 0;
	for (char *q = a->name; *q; q++) if ((unsigned char)*q < 0x21 || *q == 0x7f) *q = '_';
	a->rd = rd; a->fd = c; a->id = ++A.next_id; a->playing = 0; a->ch = ch;
	const char *gd = strstr(m, "gain_db=");
	a->db = gd ? (float)atof(gd + 8) : 0; if (a->db > 12) a->db = 12;
	a->cur = a->db <= -96 ? 0 : powf(10.0f, a->db / 20.0f);
	atomic_store(&a->gain, a->cur);
	a->played = a->underruns = a->bad = 0; a->queued = 0;
	A.apps_total++;
	atomic_store_explicit(&a->st, 1, memory_order_release);
	snprintf(r, sizeof r, "OK id=%u", a->id);
	send(c, r, strlen(r), MSG_NOSIGNAL);
	ZL_LOG(ZL_I, "app %u (%s) juda, pid %d", a->id, a->name, (int)cr.pid);
	return;
refuse:
	send(c, r, strlen(r), MSG_NOSIGNAL);
	for (int j = 0; j < nfd; j++) close(fds[j]);
	close(c);
}

static void *play_thread(void *arg)
{
	(void)arg;
	pthread_setname_np(pthread_self(), "audio-play");
	zl_log_thread_init("audio-play", 64);
	while (!g_stop) {
		struct pollfd pf[1 + MAX_APPS]; int idx[1 + MAX_APPS], n = 0;
		pf[n].fd = A.play_lfd; pf[n].events = POLLIN; idx[n++] = -1;
		for (int i = 0; i < MAX_APPS; i++) {
			struct app *a = &A.app[i];
			int st = atomic_load_explicit(&a->st, memory_order_acquire);
			if (st == 3) { app_free(a); continue; }
			if (st == 1) { pf[n].fd = a->fd; pf[n].events = POLLIN; idx[n++] = i; }
		}
		if (poll(pf, (nfds_t)n, 20) <= 0) continue;
		if (pf[0].revents & POLLIN) play_accept();
		for (int j = 1; j < n; j++) {
			if (!pf[j].revents) continue;
			struct app *a = &A.app[idx[j]];
			char c[64]; ssize_t r = recv(a->fd, c, sizeof c - 1, MSG_DONTWAIT);
			if (r > 0) {                                  /* app ka apna message: "VOLUME db=X" (jawab nahi) */
				c[r] = 0;
				if (!strncmp(c, "VOLUME", 6) && strstr(c, "db=")) set_volume(a, (float)atof(strstr(c, "db=") + 3));
				continue;
			}
			if (r == 0 || (r < 0 && errno != EAGAIN && errno != EINTR)) {   /* app band/crash: jo bacha hai baj jaaye */
				int one = 1; atomic_compare_exchange_strong(&a->st, &one, 2);
			}
		}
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
	int on = A.no_mic || (A.mic_state & 3) == 1;
	fprintf(f, "state %s\nmic %s%s%s\nmic_blocks %llu\nmic_opens %llu\nmic_reconnects %llu\n",
	        A.state || A.no_mic ? "chal_raha" : "prefill", A.no_mic ? "band" : ms[A.mic_state & 3], on ? "" : " ", on ? "" : A.mic_why, (unsigned long long)A.mic_blocks,
	        (unsigned long long)A.mic_opens, (unsigned long long)A.mic_reconnects);
	fprintf(f, "rt %s\nchannels %d\n", A.rt_desc, A.ch);
	if (!A.no_mic) fprintf(f, "mic_rt %s\n", A.mic_rt_desc);
	fprintf(f, "periods %llu\nplayed %llu\nsilence %llu\nxruns %llu\ndropped %llu\nlimited %llu\nlate_ticks %llu\nfifo %u\nprefill %u\n",
	        (unsigned long long)A.periods, (unsigned long long)A.played, (unsigned long long)A.silence, (unsigned long long)A.xruns,
	        (unsigned long long)A.dropped, (unsigned long long)A.limited, (unsigned long long)A.late_ticks, qdepth(), A.prefill);
	fprintf(f, "latency_us p50 %u p99 %u p999 %u max %llu\n", pct_of(A.hist, A.lat_n, 0.5), pct_of(A.hist, A.lat_n, 0.99),
	        pct_of(A.hist, A.lat_n, 0.999), (unsigned long long)A.lat_max);
	fprintf(f, "wake_us p50 %u p99 %u p999 %u max %llu\n", pct_of(A.whist, A.wake_n, 0.5), pct_of(A.whist, A.wake_n, 0.99),
	        pct_of(A.whist, A.wake_n, 0.999), (unsigned long long)A.wake_max);
	int na = 0;
	for (int i = 0; i < MAX_APPS; i++) na += atomic_load(&A.app[i].st) != 0;
	fprintf(f, "apps %d\napps_total %llu\napps_refused %llu\nmixed %llu\nout_silent %llu\n", na, (unsigned long long)A.apps_total,
	        (unsigned long long)A.apps_refused, (unsigned long long)A.mixed, (unsigned long long)A.out_silent);
	for (int i = 0; i < MAX_APPS; i++) {
		struct app *a = &A.app[i];
		int st = atomic_load(&a->st);
		if (!st) continue;
		fprintf(f, "app %u %s %s played %llu underruns %llu queued_ms %u gain_db %.1f ch %d\n", a->id, a->name,
		        st == 1 ? (a->playing ? "chal_raha" : "prefill") : "ja_raha", (unsigned long long)a->played,
		        (unsigned long long)a->underruns, a->queued, (double)a->db, a->ch);
	}
	fclose(f);
	rename(tmp, A.status);
}

static int usage(void)
{
	fprintf(stderr, "zl-audiod [--hw-sock P] [--cap-sock P] [--mic NODE|none] [--out-sock P] [--play-sock P] [--status F]\n"
	                "          [--channels 1|2] [--admit-runtime-us N] [--admit-sock P] [--app-prefill N] [--gain-db G] [--limit 0..1] [--prefill N] [--max-fill N] [--cpu C] [--fifo PRIO] [--no-mlock]\n");
	return 2;
}

int zl_audiod_main(int argc, char **argv)
{
	memset(&A, 0, sizeof A);
	A.hw_sock = ZL_HW_SOCK; A.cap_sock = ZL_CAP_APP_SOCK; A.mic = "/hw/mic/0";
	A.out_sock = "/run/zl/audio.sock"; A.status = "/run/zl/audio"; A.play_sock = "/run/zl/audio-play.sock";
	A.app_prefill = 2; A.ch = 1; A.admit_fd = -1; A.rt_cpu = -1; A.mic_admit_fd = -1;
	for (int i = 0; i < MAX_APPS; i++) A.app[i].fd = -1;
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
		else if (!strcmp(k, "--play-sock")) A.play_sock = v;
		else if (!strcmp(k, "--admit-runtime-us")) A.admit_rt = (uint32_t)atoi(v);
		else if (!strcmp(k, "--admit-sock")) A.admit_sock = v;
		else if (!strcmp(k, "--app-prefill")) A.app_prefill = (uint32_t)atoi(v);
		else if (!strcmp(k, "--channels")) A.ch = atoi(v);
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
	A.no_mic = !strcmp(A.mic, "none");
	if (A.app_prefill < 1 || A.app_prefill > 64 || (A.ch != 1 && A.ch != 2)) return usage();
	signal(SIGPIPE, SIG_IGN);
	struct sigaction sa = { .sa_handler = on_sig };
	sigaction(SIGTERM, &sa, NULL); sigaction(SIGINT, &sa, NULL);
	if (!A.no_mlock && mlockall(MCL_CURRENT | MCL_FUTURE)) fprintf(stderr, "zl-audiod: mlockall: %s\n", strerror(errno));

	int ofmt = A.ch == 2 ? ZL_FMT_PCM_S16_48K_1MS_STEREO : ZL_FMT_PCM_S16_48K_1MS;
	struct zl_ring_params p = { .name = "/audio/out", .slot_payload = (uint32_t)(A.ch * sizeof(struct zl_hw_pcm)), .slot_count = 256,
	                            .sample_format = (uint32_t)ofmt, .flags = A.no_mlock ? ZL_RING_NO_MLOCK : 0,
	                            .schema_hash = zl_hw_schema_hash(ofmt, "pcm"), .period_ns = PERIOD_NS };
	int e = zl_ring_create(&p, &A.out);
	if (e) { fprintf(stderr, "zl-audiod: ring: %s\n", strerror(-e)); return 1; }
	struct zl_ring_server_opts so = { .path = A.out_sock, .name = "zl-audiod" };
	if ((e = zl_ring_server_create(&so, &A.srv))) { fprintf(stderr, "zl-audiod: %s: %s\n", A.out_sock, strerror(-e)); return 1; }
	/* monitor bhi mic ki awaaz hai: token waale hi sunein */
	struct zl_node_policy pol = { .n_uid = 1, .uid = { getuid() } };
	zl_ring_server_add_node(A.srv, "/audio/out", A.out, 1000, &pol);

	/* apps ka socket */
	A.play_lfd = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0);
	struct sockaddr_un ua = { .sun_family = AF_UNIX };
	snprintf(ua.sun_path, sizeof ua.sun_path, "%s", A.play_sock);
	unlink(A.play_sock);
	if (A.play_lfd < 0 || bind(A.play_lfd, (struct sockaddr *)&ua, sizeof ua) || listen(A.play_lfd, 16)) {
		fprintf(stderr, "zl-audiod: %s: %s\n", A.play_sock, strerror(errno)); return 1;
	}
	chmod(A.play_sock, 0660);

	pthread_t mt = 0, st, pt;
	pthread_create(&st, NULL, spk_thread, NULL);
	if (!A.no_mic) pthread_create(&mt, NULL, mic_thread, NULL);    /* speaker ka CPU tay hone ka intezaar karta hai */
	pthread_create(&pt, NULL, play_thread, NULL);
	fprintf(stderr, "zl-audiod: mic %s, gain %.2f, limit %.2f, prefill %u, monitor %s /audio/out, apps %s\n", A.mic, A.gain, A.limit, A.prefill, A.out_sock, A.play_sock);
	zl_service_ready();
	int wd = zl_service_watchdog_ms();
	uint64_t next = zl_now_ns();
	while (!g_stop) {
		zl_ring_server_run_once(A.srv, 20);
		if (wd) zl_service_alive();
		if (zl_now_ns() >= next) { write_status(); next = zl_now_ns() + 500000000ull; }
	}
	pthread_join(st, NULL);
	if (mt) pthread_join(mt, NULL);
	pthread_join(pt, NULL);
	for (int i = 0; i < MAX_APPS; i++) if (atomic_load(&A.app[i].st)) app_free(&A.app[i]);
	close(A.play_lfd); unlink(A.play_sock);
	if (A.admit_fd >= 0) close(A.admit_fd);         /* contract khatam */
	if (A.mic_admit_fd >= 0) close(A.mic_admit_fd);
	write_status();
	zl_ring_server_destroy(A.srv);
	zl_ring_destroy(A.out);
	fprintf(stderr, "zl-audiod: band (played %llu, xruns %llu)\n", (unsigned long long)A.played, (unsigned long long)A.xruns);
	return 0;
}
