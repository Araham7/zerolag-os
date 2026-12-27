/* zl-ring-test: libzl-ring ke correctness tests (design ../zl-ring.md "Test plan" ka M1-M3 hissa).
 *
 *   zl-ring-test [N]        N = bade tests mein samples (default 1000000, ya env ZL_RING_N)
 *
 * Har test PASS/FAIL likhta hai. Exit code = FAIL ki ginti.
 * Readers alag processes (fork) mein, jaise asli mein app aur service.
 */
#define _GNU_SOURCE
#include "zl_ring_hot.h"
#include <fcntl.h>
#include <inttypes.h>
#include <sched.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <sys/wait.h>

static int fails;
static uint64_t N = 1000000;

#define CHECK(c, ...) do { if (!(c)) { printf("    FAIL: " __VA_ARGS__); printf("  (%s:%d)\n", __FILE__, __LINE__); return 1; } } while (0)
static void result(const char *name, int bad) { printf("%s %s\n", bad ? "FAIL" : "PASS", name); fails += bad; fflush(stdout); }

/* payload: 8-byte words, sab mein wahi value (seq). Torn read ho to words alag honge. */
#define PWORDS 4
static void fill(uint64_t *p, uint64_t v) { for (int i = 0; i < PWORDS; i++) p[i] = v * 0x9E3779B97F4A7C15ull + i; }
static int good(const uint64_t *p, uint64_t v) { for (int i = 0; i < PWORDS; i++) if (p[i] != v * 0x9E3779B97F4A7C15ull + i) return 0; return 1; }

static struct zl_ring *mk(uint32_t count, uint32_t policy)
{
	struct zl_ring_params p = { .name = "test", .slot_payload = PWORDS * 8, .slot_count = count,
	                            .policy = policy, .schema_hash = 0x1234, .period_ns = 1000000 };
	struct zl_ring *r;
	int e = zl_ring_create(&p, &r);
	if (e) { printf("create: %s\n", strerror(-e)); exit(99); }
	return r;
}

static struct zl_ring_reader *rd_new(struct zl_ring *r, uint32_t flags, uint32_t mode, uint32_t hist)
{
	int pfd; uint32_t idx;
	if (zl_ring_reader_alloc(r, flags, &pfd, &idx)) exit(98);
	struct zl_attach_opts o = { .wait_mode = mode, .history = hist };
	struct zl_ring_reader *rd;
	int e = zl_ring_attach(zl_ring_data_fd(r), pfd, &o, &rd);
	if (e) { printf("attach: %s\n", strerror(-e)); exit(97); }
	zl_ring_reader_activate(r, idx);
	return rd;
}

static int push_v(struct zl_ring *r, uint64_t v)
{
	uint64_t b[PWORDS]; fill(b, v);
	return zl_ring_push(r, b, sizeof b, zl_now_ns(), (uint32_t)v, 0);
}

/* ---------------- 1. create ke checks ---------------- */
static int t_create(void)
{
	struct zl_ring *r;
	struct zl_ring_params p = { .slot_payload = 32, .slot_count = 3 };
	CHECK(zl_ring_create(&p, &r) == -EINVAL, "slot_count 3 mana nahi hua\n");
	p.slot_count = 1;        CHECK(zl_ring_create(&p, &r) == -EINVAL, "slot_count 1\n");
	p.slot_count = 1u << 21; CHECK(zl_ring_create(&p, &r) == -EINVAL, "slot_count 2^21\n");
	p.slot_count = 8; p.slot_payload = 70000; CHECK(zl_ring_create(&p, &r) == -EINVAL, "payload 70000\n");
	p.slot_payload = 32; p.policy = 5; CHECK(zl_ring_create(&p, &r) == -EINVAL, "policy 5\n");
	p.policy = 0; CHECK(zl_ring_create(&p, &r) == 0, "sahi params pe create fail\n");
	CHECK(r->slot_size == 64, "slot_size %u (64 chahiye)\n", r->slot_size);
	CHECK(r->hdr->magic == ZL_RING_MAGIC && r->hdr->ver_minor == ZL_RING_VER_MINOR, "header\n");
	/* security: data memfd ka naya writable mmap EPERM */
	void *w = mmap(NULL, 4096, PROT_READ | PROT_WRITE, MAP_SHARED, zl_ring_data_fd(r), 0);
	CHECK(w == MAP_FAILED && errno == EPERM, "RW mmap mana nahi hua (F_SEAL_FUTURE_WRITE)\n");
	CHECK(write(zl_ring_data_fd(r), "x", 1) < 0, "write() mana nahi hua\n");
	zl_ring_destroy(r);
	return 0;
}

/* ---------------- 2. attach ke checks ---------------- */
static int fake_ring(uint32_t magic, uint16_t vmaj, int seals, size_t extra)
{
	int fd = memfd_create("fake", MFD_CLOEXEC | MFD_ALLOW_SEALING);
	size_t sz = 4096 + 8 * 64 + extra;
	if (ftruncate(fd, sz)) return -1;
	struct zl_ring_hdr h = { .magic = magic, .ver_major = vmaj, .hdr_size = 4096, .slot_size = 64, .slot_count = 8 };
	if (pwrite(fd, &h, sizeof h, 0) != sizeof h) return -1;
	if (seals) fcntl(fd, F_ADD_SEALS, F_SEAL_SHRINK | F_SEAL_GROW | F_SEAL_FUTURE_WRITE | F_SEAL_SEAL);
	return fd;
}

static int t_attach(void)
{
	struct zl_ring *r = mk(8, ZL_POLICY_OVERWRITE);
	int pfd; uint32_t idx;
	CHECK(zl_ring_reader_alloc(r, 0, &pfd, &idx) == 0, "reader_alloc\n");
	struct zl_ring_reader *rd;
	int fd = fake_ring(0xdead, 1, 1, 0);
	CHECK(zl_ring_attach(fd, pfd, NULL, &rd) == -EINVAL, "galat magic\n"); close(fd);
	fd = fake_ring(ZL_RING_MAGIC, 2, 1, 0);
	CHECK(zl_ring_attach(fd, pfd, NULL, &rd) == -EPROTONOSUPPORT, "ver_major 2\n"); close(fd);
	fd = fake_ring(ZL_RING_MAGIC, 1, 0, 0);
	CHECK(zl_ring_attach(fd, pfd, NULL, &rd) == -EINVAL, "seals ke bina\n"); close(fd);
	fd = fake_ring(ZL_RING_MAGIC, 1, 1, 4096);
	CHECK(zl_ring_attach(fd, pfd, NULL, &rd) == -EINVAL, "size geometry se alag\n"); close(fd);
	struct zl_attach_opts o = { .expect_schema = 0x9999 };
	CHECK(zl_ring_attach(zl_ring_data_fd(r), pfd, &o, &rd) == -ENOTSUP, "schema alag\n");
	o.expect_schema = 0x1234;
	CHECK(zl_ring_attach(zl_ring_data_fd(r), pfd, &o, &rd) == 0, "sahi attach\n");
	/* reader ki data mapping read-only: likhne pe SIGSEGV hi aana chahiye, yahan sirf mprotect se check */
	CHECK(mprotect((void *)rd->base, 4096, PROT_READ | PROT_WRITE) != 0, "reader ki mapping RW ban gayi\n");
	zl_ring_detach(rd);
	zl_ring_destroy(r);
	return 0;
}

/* ---------------- 3. ek process, push/pop order ---------------- */
static int t_single(void)
{
	struct zl_ring *r = mk(1024, ZL_POLICY_OVERWRITE);
	struct zl_ring_reader *rd = rd_new(r, 0, ZL_WAIT_FUTEX, 0);
	uint64_t buf[PWORDS], next = 0;
	struct zl_sample_hdr h;
	CHECK(zl_ring_pop(rd, &h, buf, sizeof buf) == -EAGAIN, "khaali ring pe pop\n");
	for (uint64_t i = 0; i < N; i++) {
		CHECK(push_v(r, i) == 0, "push %" PRIu64 "\n", i);
		if ((i & 7) == 7 || i == N - 1) {
			int n;
			while ((n = zl_ring_pop(rd, &h, buf, sizeof buf)) > 0) {
				CHECK(h.seq == (uint32_t)next && good(buf, next) && h.flags == 0, "sample %" PRIu64 " galat\n", next);
				next++;
			}
			CHECK(n == -EAGAIN, "pop %d\n", n);
		}
	}
	CHECK(next == N, "mile %" PRIu64 " / %" PRIu64 "\n", next, N);
	CHECK(rd->page->lost == 0 && rd->page->pops == N, "lost/pops counters\n");
	zl_ring_detach(rd); zl_ring_destroy(r);
	return 0;
}

/* ---------------- 4. 4 readers (alag processes), sabko saare samples ---------------- */
static int reader_child_all(struct zl_ring_reader *rd, uint64_t n)
{
	uint64_t buf[PWORDS], next = 0;
	struct zl_sample_hdr h;
	while (next < n) {
		int k = zl_ring_pop(rd, &h, buf, sizeof buf);
		if (k == -EAGAIN) { int w = zl_ring_wait(rd, zl_now_ns() + 3000000000ull); if (w == -ETIMEDOUT) return 3; continue; }
		if (k < 0) return 4;
		if (h.seq != (uint32_t)next || !good(buf, next)) return 5;
		next++;
	}
	return rd->page->lost ? 6 : 0;
}

static int t_four_readers(void)
{
	struct zl_ring *r = mk(4096, ZL_POLICY_DROP_NEWEST);   /* reliable readers: koi sample na khoye */
	struct zl_ring_reader *rds[4];
	pid_t pid[4];
	for (int i = 0; i < 4; i++) rds[i] = rd_new(r, ZL_RD_RELIABLE, ZL_WAIT_FUTEX, 0);
	for (int i = 0; i < 4; i++) if ((pid[i] = fork()) == 0) _exit(reader_child_all(rds[i], N));
	uint64_t retries = 0;
	for (uint64_t i = 0; i < N; i++)
		while (push_v(r, i) == -ENOBUFS) { retries++; sched_yield(); }   /* test ka producer: jagah ka intezaar */
	int bad = 0;
	for (int i = 0; i < 4; i++) { int st; waitpid(pid[i], &st, 0); if (!WIFEXITED(st) || WEXITSTATUS(st)) { printf("    reader %d: exit %d\n", i, WEXITSTATUS(st)); bad = 1; } }
	printf("    4 readers x %" PRIu64 " samples, producer ko %" PRIu64 " baar jagah nahi mili (ENOBUFS)\n", N, retries);
	for (int i = 0; i < 4; i++) zl_ring_detach(rds[i]);
	zl_ring_destroy(r);
	CHECK(!bad, "kisi reader ko saare samples nahi mile\n");
	return 0;
}

/* ---------------- 5. overwrite + dheema reader: got + lost == pushed, koi torn nahi ---------------- */
static int t_overwrite(void)
{
	struct zl_ring *r = mk(64, ZL_POLICY_OVERWRITE);
	struct zl_ring_reader *rd = rd_new(r, 0, ZL_WAIT_FUTEX, 0);
	uint64_t n = N / 4;
	pid_t p = fork();
	if (p == 0) {                       /* producer: poori speed */
		for (uint64_t i = 0; i < n; i++) push_v(r, i);
		zl_ring_close(r);
		_exit(0);
	}
	uint64_t buf[PWORDS], got = 0, last = 0, torn = 0, order = 0, flagged = 0;
	struct zl_sample_hdr h;
	int first = 1;
	for (;;) {
		int k = zl_ring_pop(rd, &h, buf, sizeof buf);
		if (k == -EAGAIN) { if (zl_ring_wait(rd, zl_now_ns() + 3000000000ull) == -EPIPE) { if (zl_ring_pop(rd, &h, buf, sizeof buf) == -EAGAIN) break; else goto have; } continue; }
		if (k < 0) { printf("    pop %d\n", k); return 1; }
have:
		if (!good(buf, h.seq)) torn++;
		if (!first && h.seq <= last) order++;
		if (h.flags & ZL_F_RING_LOST) flagged++;
		first = 0; last = h.seq; got++;
		if ((got & 255) == 0) { struct timespec ts = { 0, 200000 }; nanosleep(&ts, NULL); }   /* dheema reader */
	}
	waitpid(p, NULL, 0);
	uint64_t lost = rd->page->lost;
	printf("    pushed %" PRIu64 ", mile %" PRIu64 ", lost %" PRIu64 " (lost flag %" PRIu64 " baar), torn %" PRIu64 "\n", n, got, lost, flagged, torn);
	CHECK(got + lost == n, "got + lost != pushed\n");
	CHECK(torn == 0 && order == 0, "torn %" PRIu64 " ya order galat %" PRIu64 "\n", torn, order);
	CHECK(lost > 0 && flagged > 0, "dheema reader ne kuch khoya hi nahi (test kamzor)\n");
	zl_ring_detach(rd); zl_ring_destroy(r);
	return 0;
}

/* ---------------- 6. DROP_NEWEST + reliable reader ---------------- */
static int t_drop_newest(void)
{
	struct zl_ring *r = mk(64, ZL_POLICY_DROP_NEWEST);
	struct zl_ring_reader *rd = rd_new(r, ZL_RD_RELIABLE, ZL_WAIT_FUTEX, 0);
	uint64_t n = N / 4;
	int pp[2]; if (pipe(pp)) return 1;
	pid_t p = fork();
	if (p == 0) {
		uint64_t ok = 0;
		for (uint64_t i = 0; i < n; i++) if (push_v(r, i) == 0) ok++;
		uint64_t extra = 0;   /* aakhri marker: pending drops commit pe gine jaayein; marker ki koshishein alag */
		while (push_v(r, n) == -ENOBUFS) { extra++; sched_yield(); }
		ok++;
		uint64_t msg[2] = { ok, extra };
		if (write(pp[1], msg, sizeof msg) < 0) {}
		zl_ring_close(r);
		_exit(0);
	}
	uint64_t buf[PWORDS], got = 0, last = 0, bad = 0, dflag = 0;
	struct zl_sample_hdr h;
	for (;;) {
		int k = zl_ring_pop(rd, &h, buf, sizeof buf);
		if (k == -EAGAIN) { if (zl_ring_wait(rd, zl_now_ns() + 3000000000ull) == -EPIPE && zl_ring_pop(rd, &h, buf, sizeof buf) == -EAGAIN) break; else continue; }
		if (k < 0) return 1;
		if (!good(buf, h.seq) || (got && h.seq <= last)) bad++;
		if (h.flags & ZL_F_DROPPED) dflag++;
		last = h.seq; got++;
		if ((got & 255) == 0) { struct timespec ts = { 0, 200000 }; nanosleep(&ts, NULL); }
	}
	uint64_t msg[2];
	if (read(pp[0], msg, sizeof msg) != sizeof msg) return 1;
	waitpid(p, NULL, 0);
	uint64_t dropped = r->hdr->dropped;
	dropped -= msg[1];
	printf("    koshish %" PRIu64 ", ring mein gaye %" PRIu64 ", reader ko mile %" PRIu64 ", dropped %" PRIu64 ", reader lost %" PRIu64 "\n",
	       n, msg[0] - 1, got - 1, dropped, (uint64_t)rd->page->lost);
	CHECK(got == msg[0], "reliable reader ne samples khoye\n");
	CHECK(rd->page->lost == 0 && bad == 0, "lost ya galat data\n");
	CHECK(got - 1 + dropped == n, "got + dropped != koshish\n");
	CHECK(dropped > 0 && dflag > 0, "kuch drop hi nahi hua (test kamzor)\n");
	zl_ring_detach(rd); zl_ring_destroy(r);
	return 0;
}

/* ---------------- 7. chhote features ---------------- */
static int t_features(void)
{
	struct zl_ring *r = mk(16, ZL_POLICY_OVERWRITE);
	struct zl_sample_hdr h;
	uint64_t buf[PWORDS];
	for (uint64_t i = 0; i < 10; i++) push_v(r, i);
	/* history: 4 purane samples se shuru */
	struct zl_ring_reader *rd = rd_new(r, 0, ZL_WAIT_FUTEX, 4);
	CHECK(zl_ring_pop(rd, &h, buf, sizeof buf) == 32 && h.seq == 6, "history 4: pehla seq %u (6 chahiye)\n", h.seq);
	/* pop_latest */
	CHECK(zl_ring_pop_latest(rd, &h, buf, sizeof buf) == 32 && h.seq == 9, "pop_latest seq %u\n", h.seq);
	CHECK(zl_ring_pop(rd, &h, buf, sizeof buf) == -EAGAIN, "pop_latest ke baad khaali\n");
	/* read_last: aakhri sample, tail nahi hilta (naye reader ko bhi judte hi milta) */
	struct zl_ring_reader *r2 = rd_new(r, 0, ZL_WAIT_FUTEX, 0);
	CHECK(zl_ring_pop(r2, &h, buf, sizeof buf) == -EAGAIN, "naya reader khaali\n");
	CHECK(zl_ring_read_last(r2, &h, buf, sizeof buf) == 32 && h.seq == 9 && good(buf, 9), "read_last seq %u\n", h.seq);
	CHECK(zl_ring_read_last(r2, &h, buf, 8) == -EMSGSIZE && zl_ring_pop(r2, &h, buf, sizeof buf) == -EAGAIN, "read_last ke baad tail wahi\n");
	zl_ring_detach(r2);
	/* EMSGSIZE: chhota buf, tail nahi badhta, bade buf se wahi sample */
	push_v(r, 10);
	CHECK(zl_ring_pop(rd, &h, buf, 8) == -EMSGSIZE, "chhota buf\n");
	CHECK(zl_ring_pop(rd, &h, buf, sizeof buf) == 32 && h.seq == 10 && good(buf, 10), "EMSGSIZE ke baad wahi sample\n");
	/* peek / peek_end: sahi, phir overwrite pe ESTALE */
	push_v(r, 11);
	zl_peek_t tok;
	const uint64_t *pp = zl_ring_peek(rd, &h, &tok);
	CHECK(pp && h.seq == 11 && good(pp, 11), "peek\n");
	CHECK(zl_ring_peek_end(rd, &tok) == 0, "peek_end sahi\n");
	push_v(r, 12);
	pp = zl_ring_peek(rd, &h, &tok);
	CHECK(pp && h.seq == 12, "peek 2\n");
	for (uint64_t i = 13; i < 13 + 16; i++) push_v(r, i);   /* poora ring ghooma: slot overwrite */
	CHECK(zl_ring_peek_end(rd, &tok) == -ESTALE, "overwrite ke baad peek_end ESTALE nahi\n");
	/* DISCONT: mark_discont ke baad agle sample pe flag */
	while (zl_ring_pop(rd, &h, buf, sizeof buf) > 0) {}
	zl_ring_mark_discont(r);
	push_v(r, 100);
	CHECK(zl_ring_pop(rd, &h, buf, sizeof buf) == 32 && (h.flags & ZL_F_DISCONT), "DISCONT flag nahi\n");
	push_v(r, 101);
	CHECK(zl_ring_pop(rd, &h, buf, sizeof buf) == 32 && !(h.flags & ZL_F_DISCONT), "DISCONT dobara laga\n");
	/* EMSGSIZE push */
	char big[200] = { 0 };
	CHECK(zl_ring_push(r, big, sizeof big, 0, 0, 0) == -EMSGSIZE, "bada push mana nahi\n");
	/* timeout aur close */
	uint64_t t0 = zl_now_ns();
	CHECK(zl_ring_wait(rd, t0 + 50000000ull) == -ETIMEDOUT, "wait timeout\n");
	CHECK(zl_now_ns() - t0 >= 50000000ull, "timeout jaldi laut aaya\n");
	zl_ring_close(r);
	CHECK(zl_ring_wait(rd, zl_now_ns() + 1000000000ull) == -EPIPE, "close ke baad EPIPE nahi\n");
	struct zl_ring_stats st; zl_ring_stats_get(rd, &st);
	CHECK(st.state == ZL_RING_CLOSED && st.generation == 1, "stats\n");
	zl_ring_detach(rd); zl_ring_destroy(r);
	return 0;
}

/* ---------------- 8. wait modes: futex (sone/jaagne), spin, hybrid ---------------- */
static int t_wait(uint32_t mode, const char *mname, uint64_t n)
{
	struct zl_ring *r = mk(1024, ZL_POLICY_OVERWRITE);
	struct zl_ring_reader *rd = rd_new(r, 0, mode, 0);
	pid_t p = fork();
	if (p == 0) {
		for (uint64_t i = 0; i < n; i++) {
			push_v(r, i);
			if (i % 1000 == 999) { struct timespec ts = { 0, 50000 }; nanosleep(&ts, NULL); }  /* reader ko sone ka mauka */
		}
		zl_ring_close(r);
		_exit(0);
	}
	uint64_t buf[PWORDS], got = 0, stuck = 0, bad = 0, waits = 0;
	struct zl_sample_hdr h;
	for (;;) {
		int k = zl_ring_pop(rd, &h, buf, sizeof buf);
		if (k > 0) { if (!good(buf, h.seq)) bad++; got++; continue; }
		if (k != -EAGAIN) return 1;
		int w = zl_ring_wait(rd, zl_now_ns() + 2000000000ull);
		waits++;
		if (w == -ETIMEDOUT) { stuck++; break; }
		if (w == -EPIPE) { while (zl_ring_pop(rd, &h, buf, sizeof buf) > 0) got++; break; }
	}
	waitpid(p, NULL, 0);
	uint64_t lost = rd->page->lost, wakes = r->hdr->wakes;
	printf("    %s: %" PRIu64 " samples, mile %" PRIu64 ", lost %" PRIu64 ", wait %" PRIu64 " baar, producer ne %" PRIu64 " baar jagaya\n",
	       mname, n, got, lost, waits, wakes);
	CHECK(!stuck, "reader atak gaya (2 s tak koi wake nahi)\n");
	CHECK(got + lost == n && bad == 0, "got + lost != n ya galat data\n");
	if (mode == ZL_WAIT_FUTEX) CHECK(wakes > 0, "futex mode mein ek bhi wake nahi (sona test hi nahi hua)\n");
	if (mode == ZL_WAIT_SPIN) CHECK(wakes <= 1, "spin mode mein producer syscall kar raha (%" PRIu64 ")\n", wakes);
	zl_ring_detach(rd); zl_ring_destroy(r);
	return 0;
}

int main(int argc, char **argv)
{
	setvbuf(stdout, NULL, _IOLBF, 0);
	const char *e = getenv("ZL_RING_N");
	if (argc > 1) N = strtoull(argv[1], 0, 0); else if (e) N = strtoull(e, 0, 0);
	if (N < 1000) N = 1000;
	printf("zl-ring-test: N = %" PRIu64 "\n", N);
	result("create: galat params mana, data memfd pe RW mmap/write EPERM", t_create());
	result("attach: magic, version, seals, size, schema ke checks; reader mapping RO", t_attach());
	result("ek process: N samples order mein, payload sahi", t_single());
	result("4 readers (alag processes), sabko saare samples", t_four_readers());
	result("overwrite + dheema reader: got + lost == pushed, torn 0", t_overwrite());
	result("DROP_NEWEST + reliable reader: kuch nahi khoya, got + dropped == koshish", t_drop_newest());
	result("history, pop_latest, read_last, EMSGSIZE, peek ESTALE, DISCONT, timeout, close EPIPE", t_features());
	result("futex wait: sona aur jaagna, koi atka nahi", t_wait(ZL_WAIT_FUTEX, "futex", N));
	result("spin wait: producer koi syscall nahi", t_wait(ZL_WAIT_SPIN, "spin", N / 10));
	result("hybrid wait (20 us spin, phir futex)", t_wait(ZL_WAIT_HYBRID, "hybrid", N / 10));
	printf("%s: %d fail\n", fails ? "FAIL" : "PASS", fails);
	return fails;
}
