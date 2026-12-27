/* zl_log.c: libzl-log. API aur niyam: ../include/zl_log.h
 *
 * Har thread: ek zl-ring (DROP_NEWEST, process ke andar), producer = woh thread, reliable reader = flusher.
 * Record (ek slot): fmt pointer, level, args ke type + 64-bit values, strings ki copy record ke andar.
 */
#define _GNU_SOURCE
#include "zl_log.h"
#include "zl_ring_hot.h"
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/syscall.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#define MAX_THREADS 64
#define STRBUF 148

struct rec {
	const char *fmt;
	uint8_t lvl, n, slen, _pad;
	uint8_t t[8];
	uint32_t _pad2;
	union { int64_t i; uint64_t u; double f; uint64_t off; const void *p; } v[8];
	char str[STRBUF];
};
_Static_assert(sizeof(struct rec) <= 240, "record ek slot mein");

struct tlog {
	struct zl_ring *ring;
	struct zl_ring_reader *rd;
	pid_t tid;
	char name[16];
	uint32_t seq;
	uint64_t seen_dropped;
	int dead;
};

int zl_log_level = ZL_I;
static struct tlog *threads[MAX_THREADS];
static int n_threads;
static pthread_mutex_t reg_lock = PTHREAD_MUTEX_INITIALIZER;   /* sirf init/flusher, RT path pe nahi */
static pthread_mutex_t flush_lock = PTHREAD_MUTEX_INITIALIZER;
static __thread struct tlog *my;
static pthread_once_t once = PTHREAD_ONCE_INIT;
static pthread_key_t key;
static _Atomic uint64_t st_written, st_dropped, st_lines, st_sink_err;
static char proc_name[16];
/* sink */
enum { SINK_LOGD, SINK_STDERR, SINK_FILE };
static int sink = SINK_LOGD, sink_fd = -1;
static char sink_path[108] = ZL_LOG_SOCK;
static uint64_t sink_retry_ns;

static const char LV[] = "EWID";

static void *flusher(void *arg);
static void on_thread_exit(void *p) { struct tlog *t = p; if (t) t->dead = 1; }

static void setup(void)
{
	pthread_key_create(&key, on_thread_exit);
	const char *l = getenv("ZL_LOG_LEVEL");
	if (l && *l) { const char *q = strchr(LV, l[0]); if (q) zl_log_level = (int)(q - LV); }
	const char *s = getenv("ZL_LOG_SINK");
	if (s && !strcmp(s, "stderr")) sink = SINK_STDERR;
	else if (s && !strncmp(s, "file:", 5)) { sink = SINK_FILE; snprintf(sink_path, sizeof sink_path, "%s", s + 5); }
	else if (s && !strncmp(s, "logd:", 5)) snprintf(sink_path, sizeof sink_path, "%s", s + 5);
	FILE *f = fopen("/proc/self/comm", "re");
	if (f) { if (fgets(proc_name, sizeof proc_name, f)) proc_name[strcspn(proc_name, "\n")] = 0; fclose(f); }
	pthread_t th; pthread_attr_t at; pthread_attr_init(&at); pthread_attr_setdetachstate(&at, PTHREAD_CREATE_DETACHED);
	pthread_create(&th, &at, flusher, NULL);
	atexit(zl_log_flush);
}

int zl_log_thread_init(const char *name, uint32_t slots)
{
	pthread_once(&once, setup);
	if (my) return 0;
	if (!slots) slots = 256;
	struct tlog *t = calloc(1, sizeof *t);
	if (!t) return -ENOMEM;
	t->tid = (pid_t)syscall(SYS_gettid);
	if (name) snprintf(t->name, sizeof t->name, "%s", name);
	else { char b[16] = ""; pthread_getname_np(pthread_self(), b, sizeof b); snprintf(t->name, sizeof t->name, "%s", b); }
	struct zl_ring_params p = { .name = "zl-log", .slot_payload = sizeof(struct rec), .slot_count = slots,
	                            .policy = ZL_POLICY_DROP_NEWEST, .flags = ZL_RING_NO_MLOCK | ZL_RING_NO_TRACE };
	int e = zl_ring_create(&p, &t->ring);
	if (e) { free(t); return e; }
	int pfd; uint32_t idx;
	if ((e = zl_ring_reader_alloc(t->ring, ZL_RD_RELIABLE, &pfd, &idx))) { zl_ring_destroy(t->ring); free(t); return e; }
	struct zl_attach_opts ao = { .wait_mode = ZL_WAIT_SPIN };
	e = zl_ring_attach(zl_ring_data_fd(t->ring), pfd, &ao, &t->rd);
	close(pfd);
	if (e) { zl_ring_destroy(t->ring); free(t); return e; }
	zl_ring_reader_activate(t->ring, idx);
	pthread_mutex_lock(&reg_lock);
	if (n_threads >= MAX_THREADS) { pthread_mutex_unlock(&reg_lock); zl_ring_detach(t->rd); zl_ring_destroy(t->ring); free(t); return -ENOSPC; }
	threads[n_threads++] = t;
	pthread_mutex_unlock(&reg_lock);
	my = t;
	pthread_setspecific(key, t);
	return 0;
}

void zl_log_write(int lvl, const char *fmt, int n, const struct zl_log_arg *a)
{
	if (!my && zl_log_thread_init(NULL, 0)) return;
	struct zl_sample_hdr *sh;
	struct rec *r = zl_ring_reserve(my->ring, &sh);
	if (!r) { st_dropped++; return; }                         /* bhara: chhodo, ruko mat (ring agle record pe ginti lagata hai) */
	r->fmt = fmt; r->lvl = (uint8_t)lvl; r->n = (uint8_t)(n > 8 ? 8 : n);
	size_t so = 0;
	for (int i = 0; i < r->n; i++) {
		r->t[i] = a[i].t;
		if (a[i].t == ZL_LA_S) {
			const char *s = a[i].v.s ? a[i].v.s : "(null)";
			size_t room = STRBUF - so, l = strnlen(s, room);
			if (!room) { r->v[i].off = STRBUF - 1; continue; }
			if (l >= room) { l = room - 1; if (l >= 2) { memcpy(r->str + so, s, l - 2); memcpy(r->str + so + l - 2, "..", 2); } }
			else memcpy(r->str + so, s, l);
			r->str[so + l] = 0;
			r->v[i].off = so; so += l + 1;
		} else r->v[i].u = a[i].v.u;
	}
	r->slen = (uint8_t)so;
	sh->ts_ns = zl_now_ns(); sh->seq = my->seq++; sh->len = (uint16_t)(offsetof(struct rec, str) + so); sh->flags = 0;
	zl_ring_commit(my->ring);
	st_written++;
}

/* ek conversion spec ka text: spec = "%-08.3lld" jaisa, conv = aakhri akshar */
static int one(char *out, size_t cap, const char *spec, size_t sl, char conv, uint8_t t, const struct rec *r, int i)
{
	char f[32]; size_t k = 0;
	for (size_t j = 0; j < sl && k < sizeof f - 4; j++) { char c = spec[j]; if (c == 'h' || c == 'l' || c == 'j' || c == 'z' || c == 't' || c == 'L' || c == 'q') continue; f[k++] = c; }
	if (strchr("diuxXo", conv)) { f[k - 1] = 'l'; f[k++] = 'l'; f[k++] = conv; f[k] = 0;
		long long v = t == ZL_LA_F ? (long long)r->v[i].f : (long long)r->v[i].i;
		return snprintf(out, cap, f, v); }
	f[k] = 0;
	if (strchr("fFeEgGaA", conv)) { double v = t == ZL_LA_F ? r->v[i].f : t == ZL_LA_U ? (double)r->v[i].u : (double)r->v[i].i; return snprintf(out, cap, f, v); }
	if (conv == 'c') return snprintf(out, cap, f, (int)r->v[i].i);
	if (conv == 's') return snprintf(out, cap, f, t == ZL_LA_S ? r->str + r->v[i].off : "<?>");
	if (conv == 'p') return snprintf(out, cap, f, (void *)r->v[i].p);
	return snprintf(out, cap, "%.*s", (int)sl, spec);
}

static int format_rec(const struct rec *r, char *out, size_t cap)
{
	size_t o = 0; int ai = 0;
	for (const char *p = r->fmt; *p && o + 1 < cap; ) {
		if (*p != '%') { out[o++] = *p++; continue; }
		if (p[1] == '%') { out[o++] = '%'; p += 2; continue; }
		const char *s = p++;
		while (*p && strchr("-+ #0", *p)) p++;
		while (*p && ((*p >= '0' && *p <= '9') || *p == '.' || *p == '*')) p++;
		while (*p && strchr("hljztLq", *p)) p++;
		char conv = *p;
		if (!conv) break;
		p++;
		int w;
		if (!strchr("diuxXocsfFeEgGaAp", conv)) w = snprintf(out + o, cap - o, "%.*s", (int)(p - s), s);
		else if (ai >= r->n) w = snprintf(out + o, cap - o, "<?>");    /* args kam */
		else { w = one(out + o, cap - o, s, (size_t)(p - s), conv, r->t[ai], r, ai); ai++; }
		if (w < 0) break;
		o += (size_t)w < cap - o ? (size_t)w : cap - o - 1;
	}
	out[o] = 0;
	return (int)o;
}

int zl_log_format(const char *fmt, int n, const struct zl_log_arg *a, const char *strbuf, char *out, size_t cap)
{
	struct rec r; memset(&r, 0, sizeof r);
	r.fmt = fmt; r.n = (uint8_t)(n > 8 ? 8 : n);
	size_t so = 0;
	for (int i = 0; i < r.n; i++) {
		r.t[i] = a[i].t;
		if (a[i].t == ZL_LA_S) { const char *s = a[i].v.s; size_t l = strnlen(s, STRBUF - so - 1); memcpy(r.str + so, s, l); r.str[so + l] = 0; r.v[i].off = so; so += l + 1; }
		else r.v[i].u = a[i].v.u;
	}
	(void)strbuf;
	return format_rec(&r, out, cap);
}

/* ---- sink ---- */
static void sink_write(const char *buf, size_t len, int logd_fmt)
{
	if (!len) return;
	if (sink == SINK_STDERR || (sink == SINK_LOGD && sink_fd < 0 && logd_fmt)) { (void)!write(2, buf, len); return; }
	if (sink == SINK_FILE) {
		if (sink_fd < 0) sink_fd = open(sink_path, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0644);
		if (sink_fd < 0 || write(sink_fd, buf, len) < 0) st_sink_err++;
		return;
	}
	if (send(sink_fd, buf, len, MSG_NOSIGNAL) < 0) { st_sink_err++; close(sink_fd); sink_fd = -1; sink_retry_ns = zl_now_ns() + 1000000000ull; }
}

static void sink_connect(void)
{
	if (sink != SINK_LOGD || sink_fd >= 0 || zl_now_ns() < sink_retry_ns) return;
	int fd = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0);
	struct sockaddr_un a = { .sun_family = AF_UNIX };
	snprintf(a.sun_path, sizeof a.sun_path, "%s", sink_path);
	if (fd < 0 || connect(fd, (struct sockaddr *)&a, sizeof a)) { if (fd >= 0) close(fd); sink_retry_ns = zl_now_ns() + 1000000000ull; return; }
	sink_fd = fd;
}

struct line { uint64_t ts; struct tlog *t; int lvl; uint32_t seq; char text[300]; };
static int cmp_line(const void *a, const void *b) { const struct line *x = a, *y = b; return x->ts < y->ts ? -1 : x->ts > y->ts; }

/* sab rings se jo hai nikaalo, ts ke hisaab se lagao, bhejo. 1 = kuch mila */
static int drain(void)
{
	static struct line L[512];
	int nl = 0;
	pthread_mutex_lock(&reg_lock);
	int nt = n_threads;
	struct tlog *ts[MAX_THREADS]; memcpy(ts, threads, sizeof(ts[0]) * (size_t)nt);
	pthread_mutex_unlock(&reg_lock);
	for (int k = 0; k < nt && nl < 512; k++) {
		struct tlog *t = ts[k];
		struct rec r; struct zl_sample_hdr h;
		while (nl < 512) {
			int l = zl_ring_pop(t->rd, &h, &r, sizeof r);
			if (l < 0) break;
			uint64_t d = atomic_load(&t->ring->hdr->dropped);
			if (d != t->seen_dropped) {           /* producer ne beech mein chhode */
				struct line *x = &L[nl++];
				x->ts = h.ts_ns; x->t = t; x->lvl = ZL_W; x->seq = h.seq;
				snprintf(x->text, sizeof x->text, "(%llu log chhoote: ring bhara tha)", (unsigned long long)(d - t->seen_dropped));
				t->seen_dropped = d;
				if (nl >= 512) break;
			}
			struct line *x = &L[nl++];
			x->ts = h.ts_ns; x->t = t; x->lvl = r.lvl; x->seq = h.seq;
			format_rec(&r, x->text, sizeof x->text);
		}
	}
	if (!nl) return 0;
	qsort(L, (size_t)nl, sizeof L[0], cmp_line);
	sink_connect();
	int to_logd = sink == SINK_LOGD && sink_fd >= 0;
	char buf[4096]; size_t o = 0;
	pid_t pid = getpid();
	for (int i = 0; i < nl; i++) {
		char ln[420];
		int w = to_logd
			? snprintf(ln, sizeof ln, "%llu %c %d %s %s\n", (unsigned long long)L[i].ts, LV[L[i].lvl & 3], (int)L[i].t->tid, L[i].t->name[0] ? L[i].t->name : "-", L[i].text)
			: snprintf(ln, sizeof ln, "%5llu.%06llu %c %s[%d:%d] %s: %s\n", (unsigned long long)(L[i].ts / 1000000000ull),
			           (unsigned long long)(L[i].ts / 1000 % 1000000), LV[L[i].lvl & 3], proc_name, (int)pid, (int)L[i].t->tid,
			           L[i].t->name[0] ? L[i].t->name : "-", L[i].text);
		if (w < 0) continue;
		if ((size_t)w >= sizeof ln) w = sizeof ln - 1;
		if (o + (size_t)w > sizeof buf) { sink_write(buf, o, 1); o = 0; }
		memcpy(buf + o, ln, (size_t)w); o += (size_t)w;
		st_lines++;
	}
	sink_write(buf, o, 1);
	return 1;
}

static void *flusher(void *arg)
{
	(void)arg;
	pthread_setname_np(pthread_self(), "zl-log");
	for (;;) {
		pthread_mutex_lock(&flush_lock);
		int got = drain();
		pthread_mutex_unlock(&flush_lock);
		if (!got) { struct timespec ts = { 0, 5000000 }; nanosleep(&ts, NULL); }
	}
	return NULL;
}

void zl_log_flush(void)
{
	pthread_once(&once, setup);
	pthread_mutex_lock(&flush_lock);
	while (drain()) {}
	pthread_mutex_unlock(&flush_lock);
}

void zl_log_get_stats(struct zl_log_stats *st)
{
	st->written = st_written; st->lines = st_lines; st->sink_errors = st_sink_err; st->dropped = st_dropped;
}
