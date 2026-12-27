/* zl_trace.c: libzl-trace. API: ../include/zl_trace.h */
#define _GNU_SOURCE
#include "zl_trace.h"
#include "zl_ring_hot.h"
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

#define MAX_THREADS 64
#define MAX_NAMES 256

struct ev { const char *name; int64_t value; uint8_t type; };
struct tth { struct zl_ring *ring; struct zl_ring_reader *rd; pid_t tid; char name[16]; int announced; uint64_t seen_drop; };

int zl_trace_on;
static struct tth *T[MAX_THREADS];
static int nT;
static pthread_mutex_t lk = PTHREAD_MUTEX_INITIALIZER, flk = PTHREAD_MUTEX_INITIALIZER;
static __thread struct tth *me;
static int fd = -1;
static const char *names[MAX_NAMES];
static int n_names;
static char buf[65536];
static size_t bo;

static void out(const void *p, size_t n)
{
	if (bo + n > sizeof buf) { if (fd >= 0) (void)!write(fd, buf, bo); bo = 0; }
	memcpy(buf + bo, p, n); bo += n;
}
static void out_flush(void) { if (bo && fd >= 0) (void)!write(fd, buf, bo); bo = 0; }

static int name_id(const char *n)
{
	for (int i = 0; i < n_names; i++) if (names[i] == n) return i;
	if (n_names >= MAX_NAMES) return MAX_NAMES - 1;
	int id = n_names; names[n_names++] = n;
	uint16_t l = (uint16_t)strnlen(n, 200), i16 = (uint16_t)id;
	out("N", 1); out(&i16, 2); out(&l, 2); out(n, l);
	return id;
}

static int drain(void)
{
	int got = 0;
	pthread_mutex_lock(&lk); int nt = nT; struct tth *ts[MAX_THREADS]; memcpy(ts, T, sizeof(ts[0]) * (size_t)nt); pthread_mutex_unlock(&lk);
	for (int k = 0; k < nt; k++) {
		struct tth *t = ts[k];
		if (!t->announced) {
			uint32_t tid = (uint32_t)t->tid; uint16_t l = (uint16_t)strlen(t->name);
			out("T", 1); out(&tid, 4); out(&l, 2); out(t->name, l); t->announced = 1;
		}
		struct ev e; struct zl_sample_hdr h;
		while (zl_ring_pop(t->rd, &h, &e, sizeof e) >= 0) {
			uint64_t d = atomic_load(&t->ring->hdr->dropped);
			if (d != t->seen_drop) { uint32_t tid = (uint32_t)t->tid; uint64_t c = d - t->seen_drop; out("D", 1); out(&tid, 4); out(&c, 8); t->seen_drop = d; }
			uint16_t id = (uint16_t)name_id(e.name);
			uint32_t tid = (uint32_t)t->tid;
			out("E", 1); out(&e.type, 1); out(&id, 2); out(&tid, 4); out(&h.ts_ns, 8); out(&e.value, 8);
			got = 1;
		}
	}
	out_flush();
	return got;
}

static void *flusher(void *a)
{
	(void)a;
	pthread_setname_np(pthread_self(), "zl-trace");
	for (;;) {
		pthread_mutex_lock(&flk); int g = drain(); pthread_mutex_unlock(&flk);
		if (!g) { struct timespec ts = { 0, 10000000 }; nanosleep(&ts, NULL); }
	}
	return NULL;
}

void zl_trace_flush(void)
{
	if (!zl_trace_on) return;
	pthread_mutex_lock(&flk); while (drain()) {} pthread_mutex_unlock(&flk);
}

/* ring ke naam ki apni copy (shared header ka pointer ring band hone pe chala jaata hai; event naam ka
 * pointer flusher baad mein padhta hai). Har thread ka chhota cache: zyadatar ek hi pointer baar baar. */
#define MAX_RINGS 64
static struct { _Atomic int st; char name[72]; } rings[MAX_RINGS];   /* st: 0 khaali, 1 bhar raha, 2 taiyaar */
static __thread struct { const char *p; const char *n; } rc[8];
static __thread unsigned rc_i;
static const char *ring_name(const char *p)
{
	for (int i = 0; i < 8; i++) if (rc[i].p == p && !strncmp(rc[i].n + 5, p, 63)) return rc[i].n;   /* pointer dobara use ho sakta */
	char want[72]; snprintf(want, sizeof want, "ring %.63s", p);
	const char *n = NULL;
	for (int i = 0; i < MAX_RINGS && !n; i++) {
		int st = atomic_load(&rings[i].st);
		if (st == 2 && !strcmp(rings[i].name, want)) n = rings[i].name;
		else if (st == 0) {
			int z = 0;
			if (atomic_compare_exchange_strong(&rings[i].st, &z, 1)) { memcpy(rings[i].name, want, sizeof want); atomic_store(&rings[i].st, 2); n = rings[i].name; }
			else if (atomic_load(&rings[i].st) == 2 && !strcmp(rings[i].name, want)) n = rings[i].name;
		}
	}
	if (!n) return NULL;
	rc[rc_i % 8].p = p; rc[rc_i % 8].n = n; rc_i++;
	return n;
}
static void ring_hook(int dir, const char *name, uint32_t seq)
{
	const char *n = ring_name(name);
	if (n) zl_trace_event(dir ? ZL_TR_RING_POP : ZL_TR_RING_PUSH, n, seq);
}

__attribute__((constructor)) static void zl_trace_setup(void)
{
	const char *dir = getenv("ZL_TRACE_DIR");
	if (!dir || !*dir) return;
	mkdir(dir, 0755);
	char comm[16] = "?";
	FILE *f = fopen("/proc/self/comm", "re"); if (f) { if (fgets(comm, sizeof comm, f)) comm[strcspn(comm, "\n")] = 0; fclose(f); }
	char p[512]; snprintf(p, sizeof p, "%s/%s-%d.ztr", dir, comm, (int)getpid());
	fd = open(p, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
	if (fd < 0) return;
	uint32_t ver = 1, pid = (uint32_t)getpid(); char c16[16] = { 0 }; snprintf(c16, sizeof c16, "%s", comm);
	out(ZL_TRACE_MAGIC, 4); out(&ver, 4); out(&pid, 4); out(c16, 16); out_flush();
	zl_trace_on = 1;
	if (!getenv("ZL_TRACE_NO_RINGS")) zl_ring_trace_fn = ring_hook;
	pthread_t th; pthread_attr_t at; pthread_attr_init(&at); pthread_attr_setdetachstate(&at, PTHREAD_CREATE_DETACHED);
	pthread_create(&th, &at, flusher, NULL);
	atexit(zl_trace_flush);
}

int zl_trace_thread_init(const char *name, uint32_t slots)
{
	if (!zl_trace_on || me) return 0;
	if (!slots) slots = 1024;
	struct tth *t = calloc(1, sizeof *t);
	if (!t) return -ENOMEM;
	t->tid = (pid_t)syscall(SYS_gettid);
	if (name) snprintf(t->name, sizeof t->name, "%s", name); else pthread_getname_np(pthread_self(), t->name, sizeof t->name);
	struct zl_ring_params p = { .name = "zl-trace", .slot_payload = sizeof(struct ev), .slot_count = slots,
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
	pthread_mutex_lock(&lk);
	if (nT >= MAX_THREADS) { pthread_mutex_unlock(&lk); return -ENOSPC; }
	T[nT++] = t;
	pthread_mutex_unlock(&lk);
	me = t;
	return 0;
}

void zl_trace_event(int type, const char *name, int64_t value)
{
	if (!me && zl_trace_thread_init(NULL, 0)) return;
	if (!me) return;
	struct zl_sample_hdr *sh;
	struct ev *e = zl_ring_reserve(me->ring, &sh);
	if (!e) return;                          /* bhara: chhodo, ring ginta hai */
	e->name = name; e->value = value; e->type = (uint8_t)type;
	sh->ts_ns = zl_now_ns(); sh->seq = 0; sh->len = sizeof *e;
	zl_ring_commit(me->ring);
}
