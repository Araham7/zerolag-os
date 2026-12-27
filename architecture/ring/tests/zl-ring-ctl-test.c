/* zl-ring-ctl-test: zl-ring control plane (socket, TLV, fd bhejna, ijazat) ke tests.
 *
 *   zl-ring-ctl-test [FUZZ_N]     FUZZ_N = parser fuzz iterations (default 300000)
 *
 * Server (broker) is process ke ek thread mein, producer doosre thread mein. Har client alag
 * process (fork) hai, jaise asli app. Root ho to ijazat wale tests setuid/setgid se alag uid pe.
 * Exit code = FAIL ki ginti.
 */
#define _GNU_SOURCE
#include "zl_ring_hot.h"
#include "zl_ring_ctl.h"
#include "zl_ring_proto.h"
#include <dirent.h>
#include <fcntl.h>
#include <grp.h>
#include <inttypes.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>

static const char *SOCK = "/tmp/zl-ring-ctl-test.sock";
static int fails;
static struct zl_ring_server *srv;
static struct zl_ring *r_counter, *r_secret, *r_staff, *r_slow, *r_two, *r_token, *r_gone;
static _Atomic int stop_all;
static _Atomic int remove_req;    /* 1 = server thread /test/gone hataye */
static _Atomic int remove_done;

#define CHECK(c, ...) do { if (!(c)) { printf("    FAIL: " __VA_ARGS__); printf("  (line %d)\n", __LINE__); return 1; } } while (0)
static void result(const char *name, int bad) { printf("%s %s\n", bad ? "FAIL" : "PASS", name); fails += bad; fflush(stdout); }

static int count_fds(void)
{
	DIR *d = opendir("/proc/self/fd"); int n = 0;
	if (!d) return -1;
	while (readdir(d)) n++;
	closedir(d);
	return n - 3;   /* ., .., aur opendir ka apna fd */
}

/* ---------------- server + producer threads ---------------- */

static int auth_token(void *ctx, const struct zl_peer *p, const char *node, uint32_t rate, int token_fd, char *why, size_t wc)
{
	(void)ctx; (void)p; (void)rate; (void)why; (void)wc;
	if (strcmp(node, "/test/token")) return 0;
	struct stat st;
	if (token_fd < 0 || fstat(token_fd, &st) || !S_ISFIFO(st.st_mode)) return -EPERM;   /* stub: zl-capd baad mein */
	return 0;
}

static void *server_thread(void *a)
{
	(void)a;
	while (!stop_all) {
		zl_ring_server_run_once(srv, 20);
		if (remove_req == 1) { zl_ring_server_remove_node(srv, "/test/gone"); remove_req = 0; remove_done = 1; }
	}
	return NULL;
}

static void *producer_thread(void *a)
{
	(void)a;
	uint64_t i = 0;
	while (!stop_all) {
		uint64_t v = i;
		zl_ring_push(r_counter, &v, 8, zl_now_ns(), (uint32_t)i, 0);
		zl_ring_push(r_gone, &v, 8, zl_now_ns(), (uint32_t)i, 0);
		i++;
		struct timespec ts = { 0, 500000 };   /* ~2 kHz */
		nanosleep(&ts, NULL);
	}
	return NULL;
}

static struct zl_ring *mk(const char *name, uint32_t count)
{
	struct zl_ring_params p = { .name = name, .slot_payload = 8, .slot_count = count, .flags = ZL_RING_NO_MLOCK };
	struct zl_ring *r;
	if (zl_ring_create(&p, &r)) { printf("create %s fail\n", name); exit(99); }
	return r;
}

/* ---------------- raw client helpers (dushman clients ke liye) ---------------- */

static int raw_connect(void)
{
	int fd = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0);
	struct sockaddr_un a = { .sun_family = AF_UNIX };
	snprintf(a.sun_path, sizeof a.sun_path, "%s", SOCK);
	if (connect(fd, (struct sockaddr *)&a, sizeof a)) { close(fd); return -1; }
	return fd;
}

static int raw_send(int fd, struct zl_msg_builder *b, const int *fds, int nfds)
{
	long n = zl_mb_finish(b);
	return n < 0 ? (int)n : zl_msg_send(fd, b->buf, (size_t)n, fds, nfds, 0);
}

/* agla message: type (>0), 0 = EOF, -ETIMEDOUT. *code = ERROR ka code */
static int raw_recv(int fd, int ms, uint32_t *code)
{
	struct pollfd pf = { fd, POLLIN, 0 };
	if (poll(&pf, 1, ms) <= 0) return -ETIMEDOUT;
	uint8_t buf[ZL_MSG_MAX]; int fds[ZL_MSG_MAX_FDS], n = 0;
	int r = zl_msg_recv(fd, buf, sizeof buf, fds, &n);
	for (int i = 0; i < n; i++) close(fds[i]);
	if (r <= 0) return r == 0 ? 0 : r;
	struct zl_msg m;
	if (zl_msg_parse(buf, (size_t)r, &m)) return -EBADMSG;
	if (code) *code = m.code;
	return m.type;
}

static void raw_hello(struct zl_msg_builder *b, uint32_t pmin, uint32_t pmax)
{
	zl_mb_init(b, ZL_MSG_HELLO, 1, 0);
	zl_mb_u32(b, ZL_T_PROTO_MIN, pmin);
	zl_mb_u32(b, ZL_T_PROTO_MAX, pmax);
	zl_mb_str(b, ZL_T_CLIENT_NAME, "raw");
}

static int raw_hello_ok(int fd)
{
	struct zl_msg_builder b; uint32_t code;
	raw_hello(&b, 1, 1);
	return raw_send(fd, &b, NULL, 0) == 0 && raw_recv(fd, 1000, &code) == ZL_MSG_HELLO_ACK;
}

/* client child: f() chalao, exit code = result */
static int in_child(int (*f)(void *), void *arg, uid_t uid, gid_t gid)
{
	pid_t p = fork();
	if (p == 0) {
		if (gid != (gid_t)-1) { if (setgroups(0, NULL) || setgid(gid)) _exit(90); }
		if (uid != (uid_t)-1 && setuid(uid)) _exit(91);
		_exit(f(arg));
	}
	int st;
	waitpid(p, &st, 0);
	return WIFEXITED(st) ? WEXITSTATUS(st) : 100 + WTERMSIG(st);
}

/* ---------------- A. parser ---------------- */

static long build_hello(struct zl_msg_builder *b) { raw_hello(b, 1, 1); return zl_mb_finish(b); }

static int t_parser(void)
{
	struct zl_msg_builder b; struct zl_msg m;
	long n = build_hello(&b);
	CHECK(zl_msg_parse(b.buf, (size_t)n, &m) == 0 && m.type == ZL_MSG_HELLO && m.proto_min == 1 &&
	      !strcmp(m.client_name, "raw") && ZL_HAS(&m, ZL_T_CLIENT_NAME), "sahi HELLO\n");
	CHECK(zl_msg_parse(b.buf, 10, &m) == -EBADMSG, "chhota message\n");
	CHECK(zl_msg_parse(b.buf, (size_t)n - 4, &m) == -EBADMSG, "len header se alag\n");
	uint8_t x[ZL_MSG_MAX]; memcpy(x, b.buf, (size_t)n);
	x[0] ^= 1; CHECK(zl_msg_parse(x, (size_t)n, &m) == -EBADMSG, "galat magic\n"); x[0] ^= 1;
	x[2] = 2;  CHECK(zl_msg_parse(x, (size_t)n, &m) == -EPROTONOSUPPORT, "ver 2\n"); x[2] = 1;
	/* TLV len bache bytes se bada */
	memcpy(x, b.buf, (size_t)n); uint16_t big = 3000; memcpy(x + 16 + 2, &big, 2);
	CHECK(zl_msg_parse(x, (size_t)n, &m) == -EBADMSG, "TLV len bahar\n");
	/* duplicate tag */
	zl_mb_init(&b, ZL_MSG_PING, 1, 0); zl_mb_u32(&b, ZL_T_RATE_HZ, 1); zl_mb_u32(&b, ZL_T_RATE_HZ, 2);
	n = zl_mb_finish(&b); CHECK(zl_msg_parse(b.buf, (size_t)n, &m) == -EBADMSG, "tag do baar\n");
	/* u32 tag ka size galat */
	zl_mb_init(&b, ZL_MSG_PING, 1, 0); { uint64_t v = 1; zl_mb_raw(&b, ZL_T_RATE_HZ, &v, 8); }
	n = zl_mb_finish(&b); CHECK(zl_msg_parse(b.buf, (size_t)n, &m) == -EBADMSG, "u32 ka size 8\n");
	/* string mein NUL, string bahut lambi */
	zl_mb_init(&b, ZL_MSG_PING, 1, 0); zl_mb_raw(&b, ZL_T_NODE, "/a\0b", 4);
	n = zl_mb_finish(&b); CHECK(zl_msg_parse(b.buf, (size_t)n, &m) == -EBADMSG, "string mein NUL\n");
	char lng[100]; memset(lng, 'a', sizeof lng);
	zl_mb_init(&b, ZL_MSG_PING, 1, 0); zl_mb_raw(&b, ZL_T_NODE, lng, 100);
	n = zl_mb_finish(&b); CHECK(zl_msg_parse(b.buf, (size_t)n, &m) == -EBADMSG, "NODE 63 se lamba\n");
	/* anjaan tags */
	zl_mb_init(&b, ZL_MSG_PING, 1, 0); zl_mb_u32(&b, 99, 1);
	n = zl_mb_finish(&b); CHECK(zl_msg_parse(b.buf, (size_t)n, &m) == -ENOTSUP && m.unknown_required == 99, "anjaan zaroori tag\n");
	zl_mb_init(&b, ZL_MSG_PING, 1, 0); zl_mb_u32(&b, ZL_TAG_OPTIONAL | 99, 1);
	n = zl_mb_finish(&b); CHECK(zl_msg_parse(b.buf, (size_t)n, &m) == 0, "anjaan optional tag ignore\n");
	zl_mb_init(&b, 77, 1, 0);
	n = zl_mb_finish(&b); CHECK(zl_msg_parse(b.buf, (size_t)n, &m) == -ENOTSUP, "anjaan type\n");
	zl_mb_init(&b, ZL_MSG_PING, 1, 9);
	n = zl_mb_finish(&b); CHECK(zl_msg_parse(b.buf, (size_t)n, &m) == -EBADMSG, "n_fds 9\n");
	/* builder 4096 se aage nahi jaata */
	zl_mb_init(&b, ZL_MSG_PING, 1, 0);
	for (int i = 0; i < 400; i++) zl_mb_u64(&b, ZL_T_HEAD, i);
	CHECK(zl_mb_finish(&b) == -EMSGSIZE, "builder overflow\n");
	return 0;
}

/* ---------------- B. fuzz ---------------- */

static uint64_t rs = 88172645463325252ull;
static uint64_t rnd(void) { rs ^= rs << 13; rs ^= rs >> 7; rs ^= rs << 17; return rs; }

static int t_fuzz(long iters)
{
	struct zl_msg_builder b; struct zl_msg m;
	long base = build_hello(&b);
	uint8_t x[ZL_MSG_MAX];
	long ok = 0, bad = 0;
	for (long it = 0; it < iters; it++) {
		size_t n;
		if (it & 1) {                                   /* sahi message ko bigaado */
			n = (size_t)base; memcpy(x, b.buf, n);
			int flips = 1 + (int)(rnd() % 4);
			for (int k = 0; k < flips; k++) x[rnd() % n] = (uint8_t)rnd();
			if (rnd() % 4 == 0) n = (size_t)(rnd() % (n + 8));
		} else {                                        /* poora random, par sahi header ke saath bhi */
			n = 16 + (size_t)(rnd() % 200);
			for (size_t k = 0; k < n; k++) x[k] = (uint8_t)rnd();
			if (it % 4 == 0) { struct zl_msg_hdr h = { ZL_PROTO_MAGIC, 1, (uint8_t)(rnd() % 16), 1, (uint32_t)(n - 16), 0 }; memcpy(x, &h, 16); }
		}
		int e = zl_msg_parse(x, n, &m);
		if (e == 0) ok++; else bad++;
		CHECK(e == 0 || e == -EBADMSG || e == -ENOTSUP || e == -EPROTONOSUPPORT, "anjaan error %d\n", e);
	}
	printf("    %ld fuzz messages: %ld parse hue, %ld mana (crash 0)\n", iters, ok, bad);
	return 0;
}

/* ---------------- C. sahi raasta ---------------- */

static int c_happy(void *a)
{
	(void)a;
	struct zl_ring_client *c;
	if (zl_ring_client_connect(SOCK, "happy", 1000, &c)) return 2;
	struct zl_open_opts o = { .wait_mode = ZL_WAIT_FUTEX, .cap_token_fd = -1 };
	struct zl_ring_reader *rd; struct zl_stream_info info; char why[160];
	int e = zl_ring_client_open(c, "/test/counter", &o, &rd, &info, why, sizeof why);
	if (e) { printf("    open: %s (%s)\n", strerror(-e), why); return 3; }
	if (info.slot_count != 256 || info.rate_hz != 1000) return 4;
	struct zl_sample_hdr h; uint64_t v, last = 0; int got = 0;
	while (got < 500) {
		int k = zl_ring_pop(rd, &h, &v, sizeof v);
		if (k == -EAGAIN) { if (zl_ring_wait(rd, zl_now_ns() + 2000000000ull) == -ETIMEDOUT) return 5; continue; }
		if (k != 8) return 6;
		if (got && v != last + 1) return 7;           /* lagaataar, koi gap nahi */
		last = v; got++;
	}
	struct zl_ring_stats st;
	if (zl_ring_client_stats(c, info.stream_id, &st) || st.pops < 500 || st.head <= last) return 8;
	if (zl_ring_client_ping(c)) return 9;
	/* reader ki data mapping RO: likhne ki koshish SIGSEGV deti (yahan sirf mprotect se check) */
	if (mprotect((void *)rd->base, 4096, PROT_READ | PROT_WRITE) == 0) return 10;
	if (zl_ring_client_close_stream(c, info.stream_id, rd)) return 11;
	zl_ring_client_destroy(c);
	return 0;
}

static int wait_readers(const char *node, int want)
{
	for (int i = 0; i < 100; i++) {   /* 1 s tak */
		if (zl_ring_server_node_readers(srv, node) == want) return 1;
		struct timespec ts = { 0, 10000000 }; nanosleep(&ts, NULL);
	}
	return 0;
}

static int t_happy(void)
{
	int r = in_child(c_happy, NULL, -1, -1);
	CHECK(r == 0, "client step %d pe fail\n", r);
	CHECK(wait_readers("/test/counter", 0), "close ke baad reader bacha\n");
	return 0;
}

/* ---------------- D. ijazat ---------------- */

struct perm_case { const char *node; int want; };
static int c_perm(void *a)
{
	struct perm_case *pc = a;
	int fd0 = count_fds();
	struct zl_ring_client *c;
	if (zl_ring_client_connect(SOCK, "perm", 1000, &c)) return 2;
	int fd1 = count_fds();
	for (; pc->node; pc++) {
		struct zl_open_opts o = { .cap_token_fd = -1 };
		struct zl_ring_reader *rd; struct zl_stream_info info; char why[160] = "";
		int e = zl_ring_client_open(c, pc->node, &o, &rd, &info, why, sizeof why);
		if (e != pc->want) { printf("    uid %u %s: %d (%d chahiye) %s\n", (unsigned)getuid(), pc->node, e, pc->want, why); return 3; }
		if (e == -EPERM && !strstr(why, "ijazat")) return 4;
		if (e == -EPERM && count_fds() != fd1) return 5;    /* mana hone pe koi fd nahi aana chahiye */
		if (!e) zl_ring_client_close_stream(c, info.stream_id, rd);
	}
	zl_ring_client_destroy(c);
	return count_fds() == fd0 ? 0 : 6;
}

static int t_perm(void)
{
	if (geteuid() != 0) { printf("    (root nahi: setuid wale cases chhode)\n"); return 0; }
	struct perm_case as4242[] = { { "/test/secret", 0 }, { "/test/staff", -EPERM }, { 0, 0 } };
	struct perm_case asstaff[] = { { "/test/staff", 0 }, { "/test/secret", -EPERM }, { 0, 0 } };
	struct perm_case asroot[] = { { "/test/secret", -EPERM }, { "/test/counter", 0 }, { 0, 0 } };
	int r;
	CHECK((r = in_child(c_perm, as4242, 4242, 4242)) == 0, "uid 4242: step %d\n", r);
	CHECK((r = in_child(c_perm, asstaff, 1000, 4343)) == 0, "uid 1000 gid 4343: step %d\n", r);
	CHECK((r = in_child(c_perm, asroot, -1, -1)) == 0, "root (koi chhoot nahi): step %d\n", r);
	printf("    uid 4242 -> /test/secret ok, /test/staff mana; gid 4343 -> /test/staff ok; root -> /test/secret mana; mana pe 0 fd\n");
	return 0;
}

/* ---------------- E. saaf errors ---------------- */

static int c_errors(void *a)
{
	(void)a;
	struct zl_ring_client *c;
	if (zl_ring_client_connect(SOCK, "errors", 1000, &c)) return 2;
	struct zl_open_opts o = { .cap_token_fd = -1 };
	struct zl_ring_reader *rd, *rds[8]; struct zl_stream_info info, infos[8]; char why[160];
	if (zl_ring_client_open(c, "/test/nahi-hai", &o, &rd, &info, why, sizeof why) != -ENOENT) return 3;
	o.rate_hz = 1000;
	if (zl_ring_client_open(c, "/test/slow", &o, &rd, &info, why, sizeof why) != -ERANGE || !strstr(why, "100 Hz")) return 4;
	o.rate_hz = 0; o.wait_mode = 7;
	if (zl_ring_client_open(c, "/test/counter", &o, &rd, &info, why, sizeof why) != -EINVAL) return 5;
	o.wait_mode = 0;
	if (zl_ring_client_open(c, "/test/two", &o, &rds[0], &infos[0], why, sizeof why) ||
	    zl_ring_client_open(c, "/test/two", &o, &rds[1], &infos[1], why, sizeof why)) return 6;
	if (zl_ring_client_open(c, "/test/two", &o, &rd, &info, why, sizeof why) != -EBUSY) return 7;
	zl_ring_client_close_stream(c, infos[1].stream_id, rds[1]);
	zl_ring_client_close_stream(c, infos[0].stream_id, rds[0]);
	for (int i = 0; i < 8; i++) if (zl_ring_client_open(c, "/test/counter", &o, &rds[i], &infos[i], why, sizeof why)) return 8;
	if (zl_ring_client_open(c, "/test/counter", &o, &rd, &info, why, sizeof why) != -EMFILE) return 9;
	for (int i = 0; i < 8; i++) zl_ring_client_close_stream(c, infos[i].stream_id, rds[i]);
	if (zl_ring_client_close_stream(c, 999999, NULL) != -ENOENT) return 10;
	/* cap token hook: token ke bina mana, pipe token ke saath ok, do fds = kharab message */
	if (zl_ring_client_open(c, "/test/token", &o, &rd, &info, why, sizeof why) != -EPERM) return 11;
	int pp[2]; if (pipe(pp)) return 12;
	o.cap_token_fd = pp[0];
	if (zl_ring_client_open(c, "/test/token", &o, &rd, &info, why, sizeof why)) return 13;
	zl_ring_client_close_stream(c, info.stream_id, rd);
	close(pp[0]); close(pp[1]);
	zl_ring_client_destroy(c);
	return 0;
}

static int t_errors(void)
{
	int r = in_child(c_errors, NULL, -1, -1);
	CHECK(r == 0, "step %d\n", r);
	printf("    ENOENT, ERANGE (\"100 Hz\" ke saath), EINVAL, EBUSY (3rd reader), EMFILE (9th stream), ENOENT close, token EPERM/ok\n");
	return 0;
}

/* ---------------- F. dushman clients ---------------- */

static int t_hostile(void)
{
	struct zl_msg_builder b; uint32_t code;
	int fd0 = count_fds();
	struct zl_ring_server_stats s0; zl_ring_server_get_stats(srv, &s0);

	/* 1. kachra bytes */
	int fd = raw_connect();
	CHECK(send(fd, "kachra-kachra-kachra", 20, 0) == 20, "send\n");
	CHECK(raw_recv(fd, 1000, &code) == ZL_MSG_ERROR && code == EBADMSG, "kachra pe ERROR EBADMSG nahi\n");
	CHECK(raw_recv(fd, 1000, NULL) == 0, "kachra ke baad connection band nahi\n");
	close(fd);
	/* 2. HELLO se pehle OPEN */
	fd = raw_connect();
	zl_mb_init(&b, ZL_MSG_OPEN, 5, 0); zl_mb_str(&b, ZL_T_NODE, "/test/counter"); zl_mb_u32(&b, ZL_T_RATE_HZ, 0); zl_mb_u32(&b, ZL_T_WAIT_MODE, 0);
	raw_send(fd, &b, NULL, 0);
	CHECK(raw_recv(fd, 1000, &code) == ZL_MSG_ERROR && code == EPROTO && raw_recv(fd, 1000, NULL) == 0, "HELLO se pehle OPEN\n");
	close(fd);
	/* 3. 8000 bytes ka message (4096 se bada) */
	fd = raw_connect();
	{ char big[8000] = { 0 }; CHECK(send(fd, big, sizeof big, 0) == (ssize_t)sizeof big, "big send\n"); }
	CHECK(raw_recv(fd, 1000, NULL) == 0, "bade message pe connection band nahi\n");
	close(fd);
	/* 4. HELLO ke saath 8 fds, header mein n_fds 0 */
	fd = raw_connect();
	{
		int junk[8];
		for (int i = 0; i < 8; i++) junk[i] = open("/dev/null", O_RDONLY | O_CLOEXEC);
		raw_hello(&b, 1, 1);
		raw_send(fd, &b, junk, 8);
		for (int i = 0; i < 8; i++) close(junk[i]);
	}
	CHECK(raw_recv(fd, 1000, &code) == ZL_MSG_ERROR && code == EBADMSG && raw_recv(fd, 1000, NULL) == 0, "fds ginti alag\n");
	close(fd);
	/* 5. chup baitha client: HELLO timeout (300 ms) ke baad band */
	fd = raw_connect();
	uint64_t t0 = zl_now_ns();
	CHECK(raw_recv(fd, 3000, NULL) == 0, "chup client band nahi hua\n");
	uint64_t ms = (zl_now_ns() - t0) / 1000000;
	CHECK(ms >= 250 && ms < 2000, "hello timeout %" PRIu64 " ms\n", ms);
	close(fd);
	/* 6. version 2 maangne wala, duplicate tag, anjaan zaroori tag (connection bacha rahe), server wala type */
	fd = raw_connect(); raw_hello(&b, 2, 2); raw_send(fd, &b, NULL, 0);
	CHECK(raw_recv(fd, 1000, &code) == ZL_MSG_ERROR && code == EPROTONOSUPPORT && raw_recv(fd, 1000, NULL) == 0, "proto 2\n");
	close(fd);
	fd = raw_connect(); raw_hello(&b, 1, 1); zl_mb_u32(&b, ZL_T_PROTO_MIN, 1); raw_send(fd, &b, NULL, 0);
	CHECK(raw_recv(fd, 1000, &code) == ZL_MSG_ERROR && code == EBADMSG, "duplicate tag\n");
	close(fd);
	fd = raw_connect();
	CHECK(raw_hello_ok(fd), "hello\n");
	zl_mb_init(&b, ZL_MSG_PING, 7, 0); zl_mb_u32(&b, 99, 1); raw_send(fd, &b, NULL, 0);
	CHECK(raw_recv(fd, 1000, &code) == ZL_MSG_ERROR && code == ENOTSUP, "anjaan tag pe ENOTSUP nahi\n");
	zl_mb_init(&b, ZL_MSG_PING, 8, 0); zl_mb_u32(&b, ZL_TAG_OPTIONAL | 99, 1); raw_send(fd, &b, NULL, 0);
	CHECK(raw_recv(fd, 1000, NULL) == ZL_MSG_PONG, "ENOTSUP ke baad / optional tag ke saath PING nahi chala\n");
	zl_mb_init(&b, ZL_MSG_OPEN_ACK, 9, 0); raw_send(fd, &b, NULL, 0);
	CHECK(raw_recv(fd, 1000, &code) == ZL_MSG_ERROR && code == EPROTO, "client se OPEN_ACK\n");
	zl_mb_init(&b, ZL_MSG_START, 10, 0); zl_mb_u64(&b, ZL_T_STREAM_ID, 424242); raw_send(fd, &b, NULL, 0);
	CHECK(raw_recv(fd, 1000, &code) == ZL_MSG_ERROR && code == ENOENT, "anjaan stream START\n");
	close(fd);
	/* 7. jawab na padhne wala, PING ki baarish: server use band kare, aur doosre clients chalte rahein */
	fd = raw_connect();
	CHECK(raw_hello_ok(fd), "hello\n");
	{
		int flags = fcntl(fd, F_GETFL); fcntl(fd, F_SETFL, flags | O_NONBLOCK);
		long sent = 0;
		for (int i = 0; i < 200000; i++) {
			zl_mb_init(&b, ZL_MSG_PING, (uint32_t)i, 0);
			long n = zl_mb_finish(&b);
			if (send(fd, b.buf, (size_t)n, MSG_NOSIGNAL) < 0) { if (errno == EAGAIN) { struct timespec ts = { 0, 1000000 }; nanosleep(&ts, NULL); continue; } break; }
			sent++;
		}
		printf("    jawab na padhne wala client: %ld PING bheje, phir server ne band kiya\n", sent);
	}
	int fd2 = raw_connect();
	t0 = zl_now_ns();
	CHECK(raw_hello_ok(fd2), "spam ke dauran naya client nahi chala\n");
	CHECK((zl_now_ns() - t0) / 1000000 < 500, "naye client ko 500 ms se zyada\n");
	close(fd2);
	{   /* spammer ka connection server ne band kiya? (read pe EOF ya reset, jawab bache ho sakte hain) */
		int flags = fcntl(fd, F_GETFL); fcntl(fd, F_SETFL, flags & ~O_NONBLOCK);
		int closed = 0;
		for (int i = 0; i < 400000 && !closed; i++) { uint32_t cd; int t = raw_recv(fd, 1000, &cd); if (t == 0 || t == -ECONNRESET || t == -ETIMEDOUT) closed = 1; }
		CHECK(closed, "spammer band nahi hua\n");
	}
	close(fd);
	/* 8. bahut saare connections (max 16) */
	int many[24], rejected = 0;
	for (int i = 0; i < 24; i++) many[i] = raw_connect();
	for (int i = 0; i < 24; i++) if (many[i] >= 0 && raw_recv(many[i], 100, NULL) == 0) rejected++;
	for (int i = 0; i < 24; i++) if (many[i] >= 0) close(many[i]);
	CHECK(rejected >= 8, "16 se zyada connections mana nahi hue (%d)\n", rejected);
	struct timespec ts = { 0, 300000000 }; nanosleep(&ts, NULL);
	fd = raw_connect(); CHECK(raw_hello_ok(fd), "bheed ke baad client nahi chala\n"); close(fd);

	nanosleep(&ts, NULL);
	struct zl_ring_server_stats s1; zl_ring_server_get_stats(srv, &s1);
	printf("    server: %" PRIu64 " kharab messages, %" PRIu64 " clients band kiye, %" PRIu64 " bheed mein mana\n",
	       s1.bad_msgs - s0.bad_msgs, s1.dropped - s0.dropped, s1.rejected_full - s0.rejected_full);
	CHECK(count_fds() == fd0, "server process mein fd leak: %d -> %d\n", fd0, count_fds());
	CHECK(s1.clients == 0, "clients bache: %u\n", s1.clients);
	return 0;
}

/* ---------------- G. client mara (kill -9) ---------------- */

static int t_kill(void)
{
	int pp[2]; if (pipe(pp)) return 1;
	pid_t p = fork();
	if (p == 0) {
		struct zl_ring_client *c;
		if (zl_ring_client_connect(SOCK, "victim", 1000, &c)) _exit(2);
		struct zl_open_opts o = { .wait_mode = ZL_WAIT_FUTEX, .cap_token_fd = -1 };
		struct zl_ring_reader *a, *b2; struct zl_stream_info i1, i2;
		if (zl_ring_client_open(c, "/test/counter", &o, &a, &i1, NULL, 0) ||
		    zl_ring_client_open(c, "/test/counter", &o, &b2, &i2, NULL, 0)) _exit(3);
		char x = 1; if (write(pp[1], &x, 1) < 0) {}
		struct zl_sample_hdr h; uint64_t v;
		for (;;) { if (zl_ring_pop(a, &h, &v, 8) == -EAGAIN) zl_ring_wait(a, 0); }   /* futex pe soya hua */
	}
	char x; CHECK(read(pp[0], &x, 1) == 1, "child\n");
	CHECK(wait_readers("/test/counter", 2), "2 readers nahi dikhe\n");
	struct timespec ts = { 0, 50000000 }; nanosleep(&ts, NULL);
	uint64_t t0 = zl_now_ns();
	kill(p, SIGKILL); waitpid(p, NULL, 0);
	CHECK(wait_readers("/test/counter", 0), "kill -9 ke baad readers free nahi hue\n");
	uint64_t ms = (zl_now_ns() - t0) / 1000000;
	printf("    reader (futex pe soya hua) ko kill -9: dono readers %" PRIu64 " ms mein free\n", ms);
	close(pp[0]); close(pp[1]);
	return 0;
}

/* ---------------- H. node hataya: EVENT CLOSED ---------------- */

static int ev_pipe[2];
static int c_event(void *a)
{
	(void)a;
	struct zl_ring_client *c;
	if (zl_ring_client_connect(SOCK, "event", 1000, &c)) return 2;
	struct zl_open_opts o = { .cap_token_fd = -1 };
	struct zl_ring_reader *rd; struct zl_stream_info info;
	if (zl_ring_client_open(c, "/test/gone", &o, &rd, &info, NULL, 0)) return 3;
	char x = 1; if (write(ev_pipe[1], &x, 1) < 0) return 6;   /* parent ko: ab node hatao */
	uint64_t sid; uint32_t kind;
	for (int i = 0; i < 200; i++) {
		if (zl_ring_client_poll_event(c, &sid, &kind)) {
			if (sid != info.stream_id || kind != ZL_EV_CLOSED) return 4;
			zl_ring_detach(rd); zl_ring_client_destroy(c);
			return 0;
		}
		struct timespec ts = { 0, 10000000 }; nanosleep(&ts, NULL);
	}
	return 5;
}

static int t_event(void)
{
	if (pipe(ev_pipe)) return 1;
	pid_t p = fork();
	if (p == 0) _exit(c_event(NULL));
	char x;
	CHECK(read(ev_pipe[0], &x, 1) == 1, "child ne open nahi kiya\n");
	CHECK(wait_readers("/test/gone", 1), "reader nahi dikha\n");
	remove_req = 1;
	int st; waitpid(p, &st, 0);
	CHECK(WIFEXITED(st) && WEXITSTATUS(st) == 0, "client step %d\n", WEXITSTATUS(st));
	CHECK(remove_done && zl_ring_server_node_readers(srv, "/test/gone") == -ENOENT, "node nahi hata\n");
	close(ev_pipe[0]); close(ev_pipe[1]);
	return 0;
}

int main(int argc, char **argv)
{
	setvbuf(stdout, NULL, _IOLBF, 0);
	long fuzz_n = argc > 1 ? atol(argv[1]) : 300000;
	signal(SIGPIPE, SIG_IGN);
	printf("zl-ring-ctl-test: fuzz %ld, uid %u\n", fuzz_n, (unsigned)geteuid());
	result("parser: sahi message, aur har tarah ka kharab message saaf error ke saath", t_parser());
	result("fuzz: random aur bigade messages, parser kabhi crash nahi", t_fuzz(fuzz_n));

	r_counter = mk("counter", 256); r_secret = mk("secret", 64); r_staff = mk("staff", 64);
	r_slow = mk("slow", 64); r_two = mk("two", 64); r_token = mk("token", 64); r_gone = mk("gone", 64);
	struct zl_ring_server_opts so = { .path = SOCK, .name = "zl-ring-ctl-test", .max_clients = 16,
	                                  .hello_timeout_ms = 300, .authorize = auth_token };
	if (zl_ring_server_create(&so, &srv)) { printf("server create fail\n"); return 99; }
	struct zl_node_policy any = { .any = 1 }, two = { .any = 1, .max_readers = 2 }, tok = { .any = 1, .require_token = 1 };
	struct zl_node_policy sec = { .n_uid = 1, .uid = { 4242 } }, staff = { .n_gid = 1, .gid = { 4343 } };
	zl_ring_server_add_node(srv, "/test/counter", r_counter, 1000, &any);
	zl_ring_server_add_node(srv, "/test/secret", r_secret, 1000, &sec);
	zl_ring_server_add_node(srv, "/test/staff", r_staff, 1000, &staff);
	zl_ring_server_add_node(srv, "/test/slow", r_slow, 100, &any);
	zl_ring_server_add_node(srv, "/test/two", r_two, 1000, &two);
	zl_ring_server_add_node(srv, "/test/token", r_token, 1000, &tok);
	zl_ring_server_add_node(srv, "/test/gone", r_gone, 1000, &any);
	chmod(SOCK, 0666);
	pthread_t ts, tp;
	pthread_create(&ts, NULL, server_thread, NULL);
	pthread_create(&tp, NULL, producer_thread, NULL);

	result("sahi raasta: HELLO, OPEN, fds, START, 500 samples lagaataar, STATS, PING, CLOSE", t_happy());
	result("ijazat: uid/gid policy, root ko chhoot nahi, mana pe koi fd nahi", t_perm());
	result("saaf errors: ENOENT, ERANGE, EINVAL, EBUSY, EMFILE, cap token hook", t_errors());
	result("dushman clients: kachra, bade message, galat fds, chup, spam, bheed; server chalta rahe, fd leak 0", t_hostile());
	result("reader process ko kill -9: uske readers turant free", t_kill());
	result("node hataya: client ko EVENT CLOSED", t_event());

	stop_all = 1;
	pthread_join(ts, NULL); pthread_join(tp, NULL);
	zl_ring_server_destroy(srv);
	struct zl_ring *all[] = { r_counter, r_secret, r_staff, r_slow, r_two, r_token, r_gone };
	for (int i = 0; i < 7; i++) zl_ring_destroy(all[i]);
	printf("%s: %d fail\n", fails ? "FAIL" : "PASS", fails);
	return fails;
}
