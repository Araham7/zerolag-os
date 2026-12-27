/* zl_hwd.c: zl-hwd daemon (Layer 4). hwmap.toml padh ke /hw tree banata hai, har node ka ek producer
 * thread (backend), aur /run/zl/hw.sock pe zl-ring server. Data path pe zl-hwd beech mein nahi:
 * producer seedha ring (memfd) mein likhta hai, app wahi memory padhti hai.
 *
 * Rate (decimation): node hardware ki sabse tez rate (rate_hz_max) pe chalta hai. App kam rate maange to
 * us rate ka alag ring banta hai (ek baar, phir sab apps share karte hain) aur producer har N samples ka
 * average usme daalta hai. N = rate_hz_max / rate (neeche round), app ko asli rate OPEN_ACK mein milta hai.
 * PCM (mic) ko decimate nahi karte: wahan sirf poori rate.
 *
 * Sensitive node (sensitive = true): OPEN ke saath zl-capd ka token zaroori, zl-capd se verify.
 * zl-capd ijazat waapas le to stream turant band (EVENT REVOKED).
 */
#define _GNU_SOURCE
#include "zl_hw.h"
#include "zl_ring_hot.h"
#include "zl_ring_ctl.h"
#include "zl_cap.h"
#include "zl_trace.h"
#include "../../init/zl-init/zl_service.h"
#include <errno.h>
#include <math.h>
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

struct derived {                    /* ek kam-rate ring */
	struct zl_ring *ring;
	uint32_t decim, rate;
	/* sirf producer thread chhuta hai: */
	uint32_t cnt, seq;
	double   acc[6];                /* average ke liye (vec3: 3, f32: 1, gps: 3) */
	uint64_t ts;
	uint16_t flags;
};

struct hwnode {
	struct zl_hw_node_cfg cfg;
	struct zl_ring *base;
	size_t   sz;
	pthread_t th;
	int      th_ok;
	_Atomic uint32_t n_der;         /* server thread badhata (release), producer padhta (acquire) */
	struct derived der[ZL_HW_MAX_RATES];
	_Atomic uint64_t samples, late;
	_Atomic uint64_t worst_late_ns;
	uint8_t *rep; uint32_t rep_n;   /* replay: rep_n samples, har ek sz bytes */
	_Atomic uint64_t loops;
	/* gpiod: line ka fd; input pe producer thread likhta hai, output pe main thread (SET) */
	int      gfd;
	uint32_t gseq, g_last_seqno, g_dropped;
	_Atomic uint64_t g_events, g_sets, g_lat_sum_ns, g_lat_max_ns;
	_Atomic int g_value;
};

struct hwd {
	struct hwnode nodes[ZL_HW_MAX_NODES];
	int      n;
	struct zl_ring_server *srv;
	struct zl_cap_verifier *ver;
	const char *cap_sock;
	uint64_t ver_retry_ns;
	int      no_mlock;
	int      set_fd;                /* output GPIO ke liye socket (-1 = koi output node nahi) */
};

static volatile sig_atomic_t g_stop;
static void on_sig(int s) { (void)s; g_stop = 1; }

/* ---------------- sim backend ----------------
 * sine3: gyro/accel jaisa: teen axis, alag frequency (0.5, 1.3, 2.1 Hz), amplitude = value (0 = 1.0)
 * const: ek hi value (light, proximity)
 * tone:  PCM 1 kHz sine, -12 dBFS (mic)
 * gps:   ek gol chakkar (Durgapur ke paas ka point, 10 m radius), 1 Hz ke hisaab se
 */
/* chhota deterministic noise: -1 .. 1 (seed = sample ka pal, axis) */
static double noise(uint64_t ts, int axis)
{
	uint64_t x = ts * 0x9E3779B97F4A7C15ull + (uint64_t)axis * 0xBF58476D1CE4E5B9ull;
	x ^= x >> 31; x *= 0x94D049BB133111EBull; x ^= x >> 29;
	return (double)(x >> 11) / (double)(1ull << 52) - 1.0;
}

static void sim_fill(const struct zl_hw_node_cfg *c, uint64_t i, uint64_t ts_ns, void *out)
{
	double t = (double)i / c->rate_hz_max;
	double amp = c->value ? c->value : 1.0;
	if (!strncmp(c->signal, "motion_", 7) && c->format == ZL_FMT_VEC3_F32) {
		/* gyro aur accel ek hi ghumav se (zl-sensord ka test): T = ts (CLOCK_MONOTONIC, seconds).
		 * R = Rz(yaw) Rx(roll), roll = 0.5 sin(2 pi 0.25 T), yaw = 0.5 T.
		 * gyro (body) = (roll', yaw' sin roll, yaw' cos roll) + bias x 0.02 rad/s + noise 0.005
		 * accel (body) = R^T (0, 0, g) = (0, g sin roll, g cos roll) + noise 0.05 m/s2 */
		double T = (double)ts_ns * 1e-9, w = 2 * M_PI * 0.25;
		double roll = 0.5 * sin(w * T), droll = 0.5 * w * cos(w * T), dyaw = 0.5;
		struct zl_hw_vec3 *v = out;
		if (!strcmp(c->signal, "motion_gyro")) {
			v->x = (float)(droll + 0.02 + 0.005 * noise(ts_ns, 0));
			v->y = (float)(dyaw * sin(roll) + 0.005 * noise(ts_ns, 1));
			v->z = (float)(dyaw * cos(roll) + 0.005 * noise(ts_ns, 2));
		} else {
			const double g = 9.80665;
			v->x = (float)(0.05 * noise(ts_ns, 3));
			v->y = (float)(g * sin(roll) + 0.05 * noise(ts_ns, 4));
			v->z = (float)(g * cos(roll) + 0.05 * noise(ts_ns, 5));
		}
		return;
	}
	if (!strcmp(c->signal, "sine3") && c->format == ZL_FMT_VEC3_F32) {
		struct zl_hw_vec3 *v = out;
		v->x = (float)(amp * sin(2 * M_PI * 0.5 * t));
		v->y = (float)(amp * sin(2 * M_PI * 1.3 * t));
		v->z = (float)(amp * cos(2 * M_PI * 2.1 * t));
	} else if (!strcmp(c->signal, "tone") && c->format == ZL_FMT_PCM_S16_48K_1MS) {
		struct zl_hw_pcm *p = out;
		uint64_t f0 = i * ZL_HW_PCM_FRAMES;            /* 48 kHz pe pehla frame */
		for (int k = 0; k < ZL_HW_PCM_FRAMES; k++)
			p->s[k] = (int16_t)lrint(8192.0 * sin(2 * M_PI * 1000.0 * (double)(f0 + (uint64_t)k) / 48000.0));
	} else if (c->format == ZL_FMT_GPS) {
		struct zl_hw_gps *g = out;
		double a = 2 * M_PI * t / 60.0;                /* ek chakkar 60 s mein */
		g->lat = 23.5204 + 0.00009 * sin(a); g->lon = 87.3119 + 0.00009 * cos(a);
		g->alt = 70.0; g->fix = 3; g->sats = 9;
	} else if (c->format == ZL_FMT_F32) {
		struct zl_hw_f32 *v = out;
		v->v = (float)(!strcmp(c->signal, "sine3") ? amp * (1.5 + sin(2 * M_PI * 0.2 * t)) : c->value);
	} else memset(out, 0, zl_hw_format_size(c->format));
}

/* replay file padho. PCM: raw s16le (48 frames = ek block). Baaki: CSV "t_ms,v1[,v2,v3]" (# wali lines
 * comment); t_ms sirf jaankari, har line = ek sample node ki rate pe. 0 ya -errno. */
#define REPLAY_MAX 1000000u
static int nvals(int fmt);
static int load_replay(struct hwnode *n)
{
	FILE *f = fopen(n->cfg.file, "re");
	if (!f) return -errno;
	size_t cap = 4096; uint32_t cnt = 0;
	uint8_t *buf = malloc(cap * n->sz);
	if (!buf) { fclose(f); return -ENOMEM; }
	int e = 0;
	if (n->cfg.format == ZL_FMT_PCM_S16_48K_1MS) {
		struct zl_hw_pcm p;
		while (cnt < REPLAY_MAX && fread(&p, sizeof p, 1, f) == 1) {
			if (cnt == cap) { uint8_t *nb = realloc(buf, (cap *= 2) * n->sz); if (!nb) { e = -ENOMEM; break; } buf = nb; }
			memcpy(buf + (size_t)cnt++ * n->sz, &p, n->sz);
		}
	} else {
		char l[256]; int ln = 0, need = nvals(n->cfg.format);
		while (cnt < REPLAY_MAX && fgets(l, sizeof l, f)) {
			ln++;
			char *p = l; while (*p == ' ' || *p == '\t') p++;
			if (*p == '#' || *p == '\n' || !*p) continue;
			double v[6] = { 0 }; int k = 0; char *end;
			strtod(p, &end);                       /* t_ms */
			p = end;
			while (k < 6 && *p == ',') { v[k++] = strtod(p + 1, &end); if (end == p + 1) break; p = end; }
			if (k < need) { fprintf(stderr, "zl-hwd: %s: line %d mein %d values chahiye, %d mile\n", n->cfg.file, ln, need, k); e = -EINVAL; break; }
			if (cnt == cap) { uint8_t *nb = realloc(buf, (cap *= 2) * n->sz); if (!nb) { e = -ENOMEM; break; } buf = nb; }
			uint8_t *s = buf + (size_t)cnt++ * n->sz; memset(s, 0, n->sz);
			if (n->cfg.format == ZL_FMT_VEC3_F32) { struct zl_hw_vec3 *o = (void *)s; o->x = (float)v[0]; o->y = (float)v[1]; o->z = (float)v[2]; }
			else if (n->cfg.format == ZL_FMT_F32) { struct zl_hw_f32 *o = (void *)s; o->v = (float)v[0]; }
			else if (n->cfg.format == ZL_FMT_GPS) {
				struct zl_hw_gps *o = (void *)s; o->lat = v[0]; o->lon = v[1]; o->alt = v[2];
				o->fix = k > 3 ? (int)v[3] : 3; o->sats = k > 4 ? (int)v[4] : 0;
			}
		}
	}
	fclose(f);
	if (!e && !cnt) e = -ENODATA;
	if (e) { free(buf); return e; }
	n->rep = buf; n->rep_n = cnt;
	return 0;
}

static int nvals(int fmt) { return fmt == ZL_FMT_VEC3_F32 ? 3 : fmt == ZL_FMT_F32 ? 1 : fmt == ZL_FMT_GPS ? 3 : 0; }

/* ek sample ko kam-rate ring mein jodo (box average = sasta anti-alias), N pura hone pe push */
static void feed_derived(struct hwnode *n, struct derived *d, const void *s, uint64_t ts, uint16_t fl)
{
	int nv = nvals(n->cfg.format);
	if (n->cfg.format == ZL_FMT_VEC3_F32) { const struct zl_hw_vec3 *v = s; d->acc[0] += v->x; d->acc[1] += v->y; d->acc[2] += v->z; }
	else if (n->cfg.format == ZL_FMT_F32) { const struct zl_hw_f32 *v = s; d->acc[0] += v->v; }
	else if (n->cfg.format == ZL_FMT_GPS) { const struct zl_hw_gps *g = s; d->acc[0] += g->lat; d->acc[1] += g->lon; d->acc[2] += g->alt; }
	d->flags |= fl;
	d->ts = ts;                     /* window ke aakhri sample ka time */
	if (++d->cnt < d->decim) return;
	_Alignas(16) uint8_t out[256];
	memcpy(out, s, n->sz);          /* gps ke fix/sats jaise fields aakhri sample se */
	if (n->cfg.format == ZL_FMT_VEC3_F32) { struct zl_hw_vec3 *v = (void *)out; v->x = (float)(d->acc[0] / d->decim); v->y = (float)(d->acc[1] / d->decim); v->z = (float)(d->acc[2] / d->decim); }
	else if (n->cfg.format == ZL_FMT_F32) { struct zl_hw_f32 *v = (void *)out; v->v = (float)(d->acc[0] / d->decim); }
	else if (n->cfg.format == ZL_FMT_GPS) { struct zl_hw_gps *g = (void *)out; g->lat = d->acc[0] / d->decim; g->lon = d->acc[1] / d->decim; g->alt = d->acc[2] / d->decim; }
	zl_ring_push(d->ring, out, (uint16_t)n->sz, d->ts, d->seq++, d->flags);
	d->cnt = 0; d->flags = 0;
	for (int k = 0; k < nv; k++) d->acc[k] = 0;
}

/* ---------------- gpiod backend ----------------
 * Input: shuru mein ek "halat" sample, phir har edge ek sample. ts = kernel ka pal (IRQ ke waqt), isliye
 * app asli button dabne ka pal dekhti hai, aur zl-hwd ki der (kernel -> ring) alag naapi jaati hai. */
static void gpio_push(struct hwnode *n, uint64_t ts, uint32_t value, uint32_t edge, uint32_t seqno)
{
	struct zl_hw_gpio g = { .value = value, .edge = edge, .line_seqno = seqno, .dropped = n->g_dropped };
	zl_ring_push(n->base, &g, sizeof g, ts, n->gseq++, 0);
	atomic_store_explicit(&n->g_value, (int)value, memory_order_relaxed);
	n->samples++;
}

static void gpio_input(struct hwnode *n)
{
	int v = 0;
	if (zl_gpiod_get(n->gfd, &v)) fprintf(stderr, "zl-hwd: %s: value nahi padhi\n", n->cfg.path);
	gpio_push(n, zl_now_ns(), (uint32_t)v, ZL_GPIO_STATE, 0);
	struct pollfd pf = { n->gfd, POLLIN, 0 };
	while (!g_stop) {
		int r = poll(&pf, 1, 100);            /* 100 ms: band hone ka signal dekhne ke liye */
		if (r <= 0) continue;
		struct zl_gpio_ev ev[16];
		int c = zl_gpiod_read(n->gfd, ev, 16);
		if (c < 0) { if (c == -EINTR || c == -EAGAIN) continue; fprintf(stderr, "zl-hwd: %s: read %s\n", n->cfg.path, strerror(-c)); break; }
		for (int i = 0; i < c; i++) {
			ZL_TRACE_BEGIN("gpio");
			if (n->g_last_seqno && ev[i].line_seqno > n->g_last_seqno + 1) n->g_dropped += ev[i].line_seqno - n->g_last_seqno - 1;
			n->g_last_seqno = ev[i].line_seqno;
			gpio_push(n, ev[i].ts_ns, ev[i].value, ev[i].edge, ev[i].line_seqno);
			uint64_t now = zl_now_ns(), lat = now > ev[i].ts_ns ? now - ev[i].ts_ns : 0;
			n->g_lat_sum_ns += lat; n->g_events++;
			if (lat > n->g_lat_max_ns) n->g_lat_max_ns = lat;
			ZL_TRACE_END("gpio");
		}
	}
}

static int uid_allowed(const char *list, uid_t u)
{
	if (u == 0) return 1;
	for (const char *p = list; *p; ) {
		char *e; unsigned long v = strtoul(p, &e, 10);
		if (e == p) break;
		if (v == u) return 1;
		p = *e == ',' ? e + 1 : e;
	}
	return 0;
}

/* "SET node=/hw/x value=0|1" -> "OK value=V" ya "ERR why=..." (ek connection = ek kaam) */
static void set_one(struct hwd *h, int c)
{
	char m[160], r[160]; struct pollfd pf = { c, POLLIN, 0 };
	if (poll(&pf, 1, 200) <= 0) return;
	ssize_t l = recv(c, m, sizeof m - 1, 0);
	if (l <= 0) return;
	m[l] = 0;
	struct ucred cr; socklen_t cl = sizeof cr;
	char node[64] = ""; int val = -1;
	const char *np = strstr(m, "node="), *vp = strstr(m, "value=");
	if (np) sscanf(np + 5, "%63s", node);
	if (vp) val = atoi(vp + 6);
	struct hwnode *n = NULL;
	for (int i = 0; i < h->n; i++) if (!strcmp(h->nodes[i].cfg.path, node)) n = &h->nodes[i];
	if (strncmp(m, "SET ", 4) || !node[0] || (val != 0 && val != 1)) snprintf(r, sizeof r, "ERR why=bad (SET node=/hw/x value=0|1)");
	else if (getsockopt(c, SOL_SOCKET, SO_PEERCRED, &cr, &cl)) snprintf(r, sizeof r, "ERR why=bad reason=peercred");
	else if (!n) snprintf(r, sizeof r, "ERR why=no_node");
	else if (strcmp(n->cfg.subsystem, "gpiod") || !n->cfg.output) snprintf(r, sizeof r, "ERR why=not_output");
	else if (!uid_allowed(n->cfg.set_uids, cr.uid)) snprintf(r, sizeof r, "ERR why=denied uid=%u", (unsigned)cr.uid);
	else {
		int e = zl_gpiod_set(n->gfd, val);
		if (e) snprintf(r, sizeof r, "ERR why=io reason=%s", strerror(-e));
		else { n->g_sets++; gpio_push(n, zl_now_ns(), (uint32_t)val, ZL_GPIO_STATE, 0); snprintf(r, sizeof r, "OK value=%d", val); }
	}
	send(c, r, strlen(r), MSG_NOSIGNAL);
}

static void *producer(void *arg)
{
	struct hwnode *n = arg;
	if (n->cfg.cpu >= 0) {
		cpu_set_t cs; CPU_ZERO(&cs); CPU_SET(n->cfg.cpu, &cs);
		if (pthread_setaffinity_np(pthread_self(), sizeof cs, &cs))
			fprintf(stderr, "zl-hwd: %s: CPU %d pe nahi baandh paya\n", n->cfg.path, n->cfg.cpu);
	}
	if (n->cfg.fifo > 0) {
		struct sched_param sp = { .sched_priority = n->cfg.fifo };
		if (pthread_setschedparam(pthread_self(), SCHED_FIFO, &sp))
			fprintf(stderr, "zl-hwd: %s: SCHED_FIFO %d nahi mila, normal pe\n", n->cfg.path, n->cfg.fifo);
	}
	char tn[16]; snprintf(tn, sizeof tn, "hw%s", n->cfg.path + 3); pthread_setname_np(pthread_self(), tn);
	zl_trace_thread_init(tn, 4096);
	if (!strcmp(n->cfg.subsystem, "gpiod")) { gpio_input(n); return NULL; }

	uint64_t period = 1000000000ull / n->cfg.rate_hz_max;
	struct timespec next; clock_gettime(CLOCK_MONOTONIC, &next);
	_Alignas(16) uint8_t s[256];   /* sabse bada format: stereo PCM 192 bytes */
	for (uint64_t i = 0; !g_stop; i++) {
		next.tv_nsec += (long)period;
		while (next.tv_nsec >= 1000000000L) { next.tv_nsec -= 1000000000L; next.tv_sec++; }
		while (clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &next, NULL) == EINTR && !g_stop) {}
		if (g_stop) break;
		uint64_t now = zl_now_ns(), due = (uint64_t)next.tv_sec * 1000000000ull + (uint64_t)next.tv_nsec;
		uint64_t lag = now > due ? now - due : 0;
		if (lag > period) {          /* ek poora period chook gaye: hardware hota to sample khota */
			n->late++;
			if (lag > n->worst_late_ns) n->worst_late_ns = lag;
		}
		ZL_TRACE_BEGIN("sample");
		uint16_t fl = 0;
		if (n->rep) {                /* recording: ek line = ek sample; loop pe DISCONT (filter reset karein) */
			uint64_t idx = n->cfg.loop ? i % n->rep_n : (i < n->rep_n ? i : n->rep_n - 1);
			if (n->cfg.loop && i && !idx) { fl = ZL_F_DISCONT; n->loops++; }
			memcpy(s, n->rep + idx * n->sz, n->sz);
		} else sim_fill(&n->cfg, i, due, s);
		/* sim ka timestamp "hardware" ka hi hai: jis pal ka sample tha (due), userspace ka nahi */
		zl_ring_push(n->base, s, (uint16_t)n->sz, due, (uint32_t)i, fl);
		uint32_t nd = atomic_load_explicit(&n->n_der, memory_order_acquire);
		for (uint32_t k = 0; k < nd; k++) feed_derived(n, &n->der[k], s, due, fl);
		n->samples++;
		ZL_TRACE_END("sample");
	}
	return NULL;
}

/* ---------------- zl-ring server hooks ---------------- */

static struct hwnode *find(struct hwd *h, const char *path)
{
	for (int i = 0; i < h->n; i++) if (!strcmp(h->nodes[i].cfg.path, path)) return &h->nodes[i];
	return NULL;
}

static int mk_ring(struct hwd *h, struct hwnode *n, uint32_t rate, uint32_t slots, struct zl_ring **out)
{
	char nm[80]; snprintf(nm, sizeof nm, "%s@%u", n->cfg.path, rate);
	struct zl_ring_params p = {
		.name = nm, .slot_payload = (uint32_t)n->sz, .slot_count = slots, .policy = ZL_POLICY_OVERWRITE,
		.sample_format = (uint32_t)n->cfg.format, .flags = h->no_mlock ? ZL_RING_NO_MLOCK : 0,
		.schema_hash = zl_hw_schema_hash(n->cfg.format, n->cfg.unit), .period_ns = 1000000000ull / rate,
	};
	return zl_ring_create(&p, out);
}

static struct zl_ring *select_ring(void *ctx, const char *node, uint32_t rate, uint32_t *got)
{
	struct hwd *h = ctx;
	struct hwnode *n = find(h, node);
	if (!n) return NULL;
	uint32_t max = n->cfg.rate_hz_max;
	if (!rate || rate >= max) { *got = max; return n->base; }
	if (n->cfg.format == ZL_FMT_PCM_S16_48K_1MS || n->cfg.format == ZL_FMT_PCM_S16_48K_1MS_STEREO || n->cfg.format == ZL_FMT_GPIO)
		return NULL;                                             /* audio aur GPIO events: sirf poori rate */
	uint32_t decim = max / rate;
	*got = max / decim;
	uint32_t nd = atomic_load_explicit(&n->n_der, memory_order_relaxed);
	for (uint32_t k = 0; k < nd; k++) if (n->der[k].decim == decim) return n->der[k].ring;
	if (nd >= ZL_HW_MAX_RATES) { fprintf(stderr, "zl-hwd: %s pe %d se zyada rates\n", node, ZL_HW_MAX_RATES); return NULL; }
	struct derived *d = &n->der[nd];
	memset(d, 0, sizeof *d);
	uint32_t slots = 64; while (slots < *got && slots < 4096) slots <<= 1;
	if (mk_ring(h, n, *got, slots, &d->ring)) return NULL;
	d->decim = decim; d->rate = *got;
	atomic_store_explicit(&n->n_der, nd + 1, memory_order_release);   /* ab producer ise bharega */
	return d->ring;
}

static int authorize(void *ctx, const struct zl_peer *peer, const char *node, uint32_t rate, int tok, char *why, size_t cap)
{
	struct hwd *h = ctx;
	if (!h->ver && zl_now_ns() >= h->ver_retry_ns) {
		if (zl_cap_verifier_connect(h->cap_sock, &h->ver)) { h->ver = NULL; h->ver_retry_ns = zl_now_ns() + 500000000ull; }
	}
	if (!h->ver) { snprintf(why, cap, "zl-capd se baat nahi ho pa rahi, %s band", node); return -EPERM; }
	int e = zl_cap_ring_authorize(h->ver, peer, node, rate, tok, why, cap);
	if (e == -ECONNRESET) { zl_cap_verifier_close(h->ver); h->ver = NULL; snprintf(why, cap, "zl-capd chala gaya"); return -EPERM; }
	return e;
}

static void write_nodes(struct hwd *h, const char *path)
{
	if (!path) return;
	char tmp[256]; snprintf(tmp, sizeof tmp, "%s.tmp", path);
	FILE *f = fopen(tmp, "we");
	if (!f) return;
	fprintf(f, "%-14s %-12s %8s %-8s %-9s %7s %10s %6s %s\n", "NODE", "FORMAT", "RATE_HZ", "UNIT", "SENSITIVE", "READERS", "SAMPLES", "LATE", "RATES_IN_USE");
	for (int i = 0; i < h->n; i++) {
		struct hwnode *n = &h->nodes[i];
		char rates[96]; int o = snprintf(rates, sizeof rates, "%u", n->cfg.rate_hz_max);
		uint32_t nd = atomic_load(&n->n_der);
		for (uint32_t k = 0; k < nd && o < (int)sizeof rates - 12; k++) o += snprintf(rates + o, sizeof rates - (size_t)o, ",%u", n->der[k].rate);
		fprintf(f, "%-14s %-12s %8u %-8s %-9s %7d %10llu %6llu %s\n", n->cfg.path, zl_hw_format_name(n->cfg.format),
		        n->cfg.rate_hz_max, n->cfg.unit[0] ? n->cfg.unit : "-", n->cfg.sensitive ? "yes" : "no",
		        zl_ring_server_node_readers(h->srv, n->cfg.path), (unsigned long long)n->samples,
		        (unsigned long long)n->late, rates);
		if (n->rep) fprintf(f, "  replay %s samples %u loops %llu\n", n->cfg.file, n->rep_n, (unsigned long long)n->loops);
		if (!strcmp(n->cfg.subsystem, "gpiod")) {
			uint64_t ev = n->g_events;
			fprintf(f, "  gpio %s line %u %s value %d events %llu dropped %u kernel_to_ring_us avg %.1f max %.1f sets %llu\n",
			        n->cfg.chip, n->cfg.line, n->cfg.output ? "output" : "input", atomic_load(&n->g_value), (unsigned long long)ev,
			        n->g_dropped, ev ? (double)n->g_lat_sum_ns / (double)ev / 1000.0 : 0.0, (double)n->g_lat_max_ns / 1000.0,
			        (unsigned long long)n->g_sets);
		}
	}
	fclose(f);
	rename(tmp, path);
}

static void usage(void)
{
	fprintf(stderr, "zl-hwd [--map FILE] [--sock PATH] [--set-sock PATH] [--cap-verify-sock PATH] [--nodes FILE] [--no-mlock] [--check]\n"
	                "  --set-sock output GPIO nodes ka socket (default " ZL_HW_SET_SOCK ")\n"
	                "  --map     hwmap.toml (default /etc/zl/hwmap.toml)\n"
	                "  --sock    apps ka socket (default " ZL_HW_SOCK ")\n"
	                "  --nodes   halat file (default " ZL_HW_NODES_FILE ")\n"
	                "  --check   sirf hwmap.toml jaancho aur nodes dikhao, daemon mat chalao\n");
}

int zl_hwd_main(int argc, char **argv)
{
	const char *map = "/etc/zl/hwmap.toml", *sock = ZL_HW_SOCK, *nodes_path = ZL_HW_NODES_FILE, *set_sock = ZL_HW_SET_SOCK;
	int check = 0;
	static struct hwd H;
	struct hwd *h = &H;
	memset(h, 0, sizeof *h);
	h->cap_sock = ZL_CAP_VERIFY_SOCK; h->set_fd = -1;
	for (int i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "--no-mlock")) h->no_mlock = 1;
		else if (!strcmp(argv[i], "--check")) check = 1;
		else if (i + 1 < argc && !strcmp(argv[i], "--map")) map = argv[++i];
		else if (i + 1 < argc && !strcmp(argv[i], "--sock")) sock = argv[++i];
		else if (i + 1 < argc && !strcmp(argv[i], "--cap-verify-sock")) h->cap_sock = argv[++i];
		else if (i + 1 < argc && !strcmp(argv[i], "--nodes")) nodes_path = argv[++i];
		else if (i + 1 < argc && !strcmp(argv[i], "--set-sock")) set_sock = argv[++i];
		else { usage(); return 2; }
	}
	struct zl_hw_node_cfg cfg[ZL_HW_MAX_NODES];
	int e = zl_hwmap_load(map, cfg, ZL_HW_MAX_NODES, &h->n);
	if (e) { fprintf(stderr, "zl-hwd: %s nahi padh paya: %s\n", map, strerror(-e)); return 1; }
	if (!h->n) { fprintf(stderr, "zl-hwd: %s mein koi sahi node nahi\n", map); return 1; }
	if (check) {
		for (int i = 0; i < h->n; i++)
			printf("%-14s %-12s %6u Hz  %-6s slots %-5u %s\n", cfg[i].path, zl_hw_format_name(cfg[i].format), cfg[i].rate_hz_max,
			       cfg[i].unit, cfg[i].slots, cfg[i].sensitive ? "sensitive" : "");
		return 0;
	}
	signal(SIGPIPE, SIG_IGN);
	struct sigaction sa = { .sa_handler = on_sig };
	sigaction(SIGTERM, &sa, NULL); sigaction(SIGINT, &sa, NULL);

	struct zl_ring_server_opts so = { .path = sock, .name = "zl-hwd", .authorize = authorize, .auth_ctx = h,
	                                  .select_ring = select_ring, .select_ctx = h };
	if ((e = zl_ring_server_create(&so, &h->srv))) { fprintf(stderr, "zl-hwd: %s: %s\n", sock, strerror(-e)); return 1; }

	int ok = 0;
	for (int i = 0; i < h->n; i++) {
		struct hwnode *n = &h->nodes[ok];
		memset(n, 0, sizeof *n);
		n->cfg = cfg[i];
		n->sz = zl_hw_format_size(n->cfg.format);
		n->gfd = -1;
		if (!strcmp(n->cfg.subsystem, "gpiod")) {
			char gw[160];
			if ((e = zl_gpiod_open(&n->cfg, n->cfg.value != 0, &n->gfd, gw, sizeof gw))) {
				fprintf(stderr, "zl-hwd: %s: GPIO: %s, node chhoda\n", n->cfg.path, gw); continue;
			}
		}
		if (!strcmp(n->cfg.signal, "replay")) {
			if ((e = load_replay(n))) { fprintf(stderr, "zl-hwd: %s: replay file %s: %s, node chhoda\n", n->cfg.path, n->cfg.file, strerror(-e)); continue; }
			fprintf(stderr, "zl-hwd: %s: %s se %u samples (%.1f s), %s\n", n->cfg.path, n->cfg.file, n->rep_n,
			        (double)n->rep_n / n->cfg.rate_hz_max, n->cfg.loop ? "loop" : "aakhri pe ruko");
		}
		if ((e = mk_ring(h, n, n->cfg.rate_hz_max, n->cfg.slots, &n->base))) {
			fprintf(stderr, "zl-hwd: %s ka ring nahi bana: %s (mlock? --no-mlock)\n", n->cfg.path, strerror(-e)); free(n->rep);
			if (n->gfd >= 0) close(n->gfd);
			continue;
		}
		struct zl_node_policy pol = { .any = 1, .require_token = (uint32_t)n->cfg.sensitive };
		if ((e = zl_ring_server_add_node(h->srv, n->cfg.path, n->base, n->cfg.rate_hz_max, &pol))) {
			fprintf(stderr, "zl-hwd: %s add nahi hua: %s\n", n->cfg.path, strerror(-e)); zl_ring_destroy(n->base); free(n->rep);
			if (n->gfd >= 0) close(n->gfd);
			continue;
		}
		if (n->gfd >= 0 && n->cfg.output) {          /* output: shuru ki halat abhi, phir har SET pe */
			int v = 0; zl_gpiod_get(n->gfd, &v);
			gpio_push(n, zl_now_ns(), (uint32_t)v, ZL_GPIO_STATE, 0);
		}
		ok++;
	}
	h->n = ok;
	int outs = 0;
	for (int i = 0; i < h->n; i++) {
		struct hwnode *n = &h->nodes[i];
		if (n->gfd >= 0 && n->cfg.output) { outs++; continue; }    /* output ka thread nahi: SET main loop mein */
		n->th_ok = !pthread_create(&n->th, NULL, producer, n);
	}
	if (outs) {
		struct sockaddr_un a = { .sun_family = AF_UNIX };
		snprintf(a.sun_path, sizeof a.sun_path, "%s", set_sock);
		unlink(set_sock);
		h->set_fd = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
		if (h->set_fd < 0 || bind(h->set_fd, (struct sockaddr *)&a, sizeof a) || listen(h->set_fd, 8)) {
			fprintf(stderr, "zl-hwd: %s: %s (output GPIO nahi likhe jaayenge)\n", set_sock, strerror(errno));
			if (h->set_fd >= 0) close(h->set_fd);
			h->set_fd = -1;
		} else chmod(set_sock, 0666);            /* kaun likhe, ye set_uids tay karta hai (SO_PEERCRED) */
	}
	fprintf(stderr, "zl-hwd: %d nodes, socket %s\n", h->n, sock);
	write_nodes(h, nodes_path);
	zl_service_ready();

	int wd = zl_service_watchdog_ms();
	uint64_t next_status = zl_now_ns() + 1000000000ull;
	while (!g_stop) {
		zl_ring_server_run_once(h->srv, 20);
		if (h->ver) {
			uid_t uid; char node[64]; int r;
			while ((r = zl_cap_verifier_next_revoke(h->ver, &uid, node, sizeof node)) == 1)
				zl_ring_server_revoke(h->srv, uid, node);
			if (r == -ECONNRESET) { zl_cap_verifier_close(h->ver); h->ver = NULL; }
		}
		for (int k = 0; h->set_fd >= 0 && k < 8; k++) {
			int c = accept4(h->set_fd, NULL, NULL, SOCK_CLOEXEC);
			if (c < 0) break;
			set_one(h, c); close(c);
		}
		if (wd) zl_service_alive();
		if (zl_now_ns() >= next_status) { write_nodes(h, nodes_path); next_status = zl_now_ns() + 1000000000ull; }
	}
	for (int i = 0; i < h->n; i++) if (h->nodes[i].th_ok) pthread_join(h->nodes[i].th, NULL);
	zl_ring_server_destroy(h->srv);
	for (int i = 0; i < h->n; i++) {
		zl_ring_destroy(h->nodes[i].base);
		free(h->nodes[i].rep);
		if (h->nodes[i].gfd >= 0) close(h->nodes[i].gfd);
		for (uint32_t k = 0; k < h->nodes[i].n_der; k++) zl_ring_destroy(h->nodes[i].der[k].ring);
	}
	if (h->ver) zl_cap_verifier_close(h->ver);
	if (nodes_path) unlink(nodes_path);
	if (h->set_fd >= 0) { close(h->set_fd); unlink(set_sock); }
	fprintf(stderr, "zl-hwd: band\n");
	return 0;
}
