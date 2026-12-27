/* zl-ring-crash-test: producer/broker crash handling (design ../zl-ring.md "Failure aur crash cases", M6).
 *
 * Har test mein broker (server + producer) alag process hai, aur app (zl_stream) alag process.
 * Parent zl-init jaisa kaam karta hai: broker ko kill -9 karta hai aur naya chalata hai.
 * Exit code = FAIL ki ginti.
 */
#define _GNU_SOURCE
#include "zl_ring_hot.h"
#include "zl_ring_ctl.h"
#include <dirent.h>
#include <inttypes.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <sys/wait.h>

static const char *SOCK = "/tmp/zl-ring-crash-test.sock";
static const char *NODE = "/test/mic";
static int fails;
#define CHECK(c, ...) do { if (!(c)) { printf("    FAIL: " __VA_ARGS__); printf("  (line %d)\n", __LINE__); return 1; } } while (0)
static void result(const char *name, int bad) { printf("%s %s\n", bad ? "FAIL" : "PASS", name); fails += bad; fflush(stdout); }

#define PW 4
static void fill(uint64_t *p, uint64_t v) { for (int i = 0; i < PW; i++) p[i] = v * 0x9E3779B97F4A7C15ull + i; }
static int good(const uint64_t *p, uint64_t v) { for (int i = 0; i < PW; i++) if (p[i] != v * 0x9E3779B97F4A7C15ull + i) return 0; return 1; }
static void msleep(int ms) { struct timespec ts = { ms / 1000, (long)(ms % 1000) * 1000000L }; nanosleep(&ts, NULL); }

static int count_fds(void)
{
	DIR *d = opendir("/proc/self/fd"); int n = 0;
	if (!d) return -1;
	while (readdir(d)) n++;
	closedir(d);
	return n - 3;
}

/* ---------------- broker process ---------------- */

enum { B_NORMAL, B_MIDWRITE, B_MOVE, B_CLOSE };
static struct zl_ring_server *srv;
static _Atomic int b_req;            /* 1 = replace, 2 = remove (server thread karega) */
static _Atomic int b_done;
static struct zl_ring *b_new;
static _Atomic int b_stop;

static void *b_server(void *a)
{
	(void)a;
	while (!b_stop) {
		zl_ring_server_run_once(srv, 10);
		if (b_req == 1) { zl_ring_server_replace_node(srv, NODE, b_new, 2000); b_req = 0; b_done = 1; }
		if (b_req == 2) { zl_ring_server_remove_node(srv, NODE); b_req = 0; b_done = 1; }
	}
	return NULL;
}

static struct zl_ring *mkring(void)
{
	struct zl_ring_params p = { .name = "mic", .slot_payload = PW * 8, .slot_count = 256, .flags = ZL_RING_NO_MLOCK };
	struct zl_ring *r;
	if (zl_ring_create(&p, &r)) _exit(90);
	return r;
}

static void broker(int mode, int run_ms)
{
	struct zl_ring *r = mkring();
	struct zl_ring_server_opts so = { .path = SOCK, .name = "crash-broker" };
	if (zl_ring_server_create(&so, &srv)) _exit(91);
	struct zl_node_policy any = { .any = 1 };
	zl_ring_server_add_node(srv, NODE, r, 2000, &any);
	pthread_t t;
	pthread_create(&t, NULL, b_server, NULL);
	uint64_t t0 = zl_now_ns(), v = 0;
	struct zl_ring *old = NULL;
	for (;;) {
		uint64_t ms = (zl_now_ns() - t0) / 1000000;
		if (run_ms && ms >= (uint64_t)run_ms) break;
		if (mode == B_MIDWRITE && v == 300) {
			/* beech write mein maut: slot ka seq odd, head nahi badha */
			struct zl_sample_hdr *sh;
			uint64_t *p = zl_ring_reserve(r, &sh);
			p[0] = 0xdead; p[1] = 0xbeef;            /* aadha payload */
			raise(SIGKILL);
		}
		if (mode == B_MOVE && ms >= 800 && !old) {    /* producer ka "restart": naya ring */
			b_new = mkring(); old = r;
			b_req = 1; while (!b_done) msleep(1);
			zl_ring_close(old);                       /* purana ring band: us pe soye readers turant jaagein */
			r = b_new; v = 0;                         /* naya ring, counter shuru se */
		}
		if (mode == B_CLOSE && ms >= 800 && !b_done && !b_req) b_req = 2;
		uint64_t pl[PW]; fill(pl, v);
		zl_ring_push(r, pl, sizeof pl, zl_now_ns(), (uint32_t)v, 0);
		v++;
		msleep(0); struct timespec ts = { 0, 500000 }; nanosleep(&ts, NULL);   /* ~2 kHz */
	}
	int code = 0;
	if (mode == B_MOVE && (!old || old->used_mask != 0)) code = 7;   /* purane ring ke reader pages free hue? */
	b_stop = 1; pthread_join(t, NULL);
	zl_ring_server_destroy(srv);
	_exit(code);
}

static pid_t start_broker(int mode, int run_ms)
{
	pid_t p = fork();
	if (p == 0) broker(mode, run_ms);
	for (int i = 0; i < 200; i++) {               /* socket bane tak */
		struct zl_ring_client *c;
		if (!zl_ring_client_connect(SOCK, "probe", 200, &c)) { zl_ring_client_destroy(c); return p; }
		msleep(5);
	}
	return p;
}

/* ---------------- app process (zl_stream) ---------------- */

struct cres {
	int final_rc;                    /* aakhri fatal code (0 = time poora) */
	uint64_t got, got_after, discont, viol, torn, maxgap_ns, last_before, t_fatal_ns;
	uint32_t reconnects, moves;
	int fd_ok;
};

static int want_after;   /* >0: itne samples restart ke baad mil jaayein to ruko (dheeme emulator pe bhi) */
static void app(int out, int total_ms, int retry_ms)
{
	struct cres r = { 0 };
	int fd0 = count_fds();
	struct zl_stream_opts o = { .open = { .wait_mode = ZL_WAIT_FUTEX, .cap_token_fd = -1 }, .client_name = "app",
	                            .retry_ms = (uint32_t)retry_ms, .check_ms = 50 };
	struct zl_stream *s;
	if (zl_stream_open(SOCK, NODE, &o, &s)) { r.final_rc = -1000; goto out; }
	uint64_t t0 = zl_now_ns(), last_t = 0, last_v = 0;
	int have = 0, after = 0;
	while ((zl_now_ns() - t0) / 1000000 < (uint64_t)total_ms) {
		struct zl_sample_hdr h; uint64_t pl[PW];
		int k = zl_stream_pop(s, &h, pl, sizeof pl);
		if (k == -EAGAIN) {
			int w = zl_stream_wait(s, zl_now_ns() + 200000000ull);
			if (w == 0 || w == -ETIMEDOUT || w == -EINTR) continue;
			k = w;
		}
		if (k < 0) { r.final_rc = k; r.t_fatal_ns = zl_now_ns(); break; }
		uint64_t now = zl_now_ns();
		if (!good(pl, h.seq)) r.torn++;
		if (h.flags & ZL_F_DISCONT) { r.discont++; if (!after) r.last_before = last_v; after = 1; }
		else if (have && h.seq != last_v + 1 && !(h.flags & ZL_F_RING_LOST)) r.viol++;
		if (have && now - last_t > r.maxgap_ns) r.maxgap_ns = now - last_t;
		last_t = now; last_v = h.seq; have = 1;
		r.got++; if (after) r.got_after++;
		if (want_after && (int)r.got_after >= want_after) break;
	}
	struct zl_stream_stats st; zl_stream_get_stats(s, &st);
	r.reconnects = st.reconnects; r.moves = st.moves;
	zl_stream_close(s);
	r.fd_ok = count_fds() == fd0;
out:
	if (write(out, &r, sizeof r) < 0) {}
	_exit(0);
}

static pid_t start_app(int *rfd, int total_ms, int retry_ms)
{
	int pp[2]; if (pipe(pp)) exit(98);
	pid_t p = fork();
	if (p == 0) { close(pp[0]); app(pp[1], total_ms, retry_ms); }
	close(pp[1]); *rfd = pp[0];
	return p;
}

static int app_result(pid_t p, int rfd, struct cres *r)
{
	int ok = read(rfd, r, sizeof *r) == sizeof *r;
	close(rfd); waitpid(p, NULL, 0);
	return ok;
}

static void kill_wait(pid_t p) { kill(p, SIGKILL); waitpid(p, NULL, 0); }

/* ---------------- tests ---------------- */

static int t_restart(void)
{
	pid_t b1 = start_broker(B_NORMAL, 0);
	int rfd; pid_t a = start_app(&rfd, 2500, 3000);
	msleep(800);
	kill_wait(b1);                        /* broker (producer) ko kill -9 */
	msleep(200);                          /* zl-init ka restart ka waqt */
	pid_t b2 = start_broker(B_NORMAL, 0);
	struct cres r;
	CHECK(app_result(a, rfd, &r), "app ka result nahi\n");
	kill_wait(b2);
	printf("    mile %" PRIu64 " (restart ke baad %" PRIu64 "), reconnect %u, DISCONT %" PRIu64 ", sabse bada gap %" PRIu64 " ms, order galat %" PRIu64 ", torn %" PRIu64 "\n",
	       r.got, r.got_after, r.reconnects, r.discont, r.maxgap_ns / 1000000, r.viol, r.torn);
	CHECK(r.final_rc == 0, "app ruk gayi: %d\n", r.final_rc);
	CHECK(r.reconnects == 1 && r.discont == 1 && r.got_after > 100, "app wapas nahi judi\n");
	CHECK(r.viol == 0 && r.torn == 0, "data galat\n");
	CHECK(r.maxgap_ns < 1000000000ull, "gap 1 s se zyada\n");
	CHECK(r.fd_ok, "app mein fd leak\n");
	return 0;
}

static int t_midwrite(void)
{
	pid_t b1 = start_broker(B_MIDWRITE, 0);
	want_after = 200;
	int rfd; pid_t a = start_app(&rfd, 15000, 3000);
	want_after = 0;
	waitpid(b1, NULL, 0);                 /* broker 300 samples ke baad beech write mein khud mara */
	msleep(150);
	pid_t b2 = start_broker(B_NORMAL, 0);
	struct cres r;
	CHECK(app_result(a, rfd, &r), "app ka result nahi\n");
	kill_wait(b2);
	printf("    crash se pehle aakhri sample %" PRIu64 " (299 chahiye), torn %" PRIu64 ", reconnect %u, restart ke baad %" PRIu64 "\n",
	       r.last_before, r.torn, r.reconnects, r.got_after);
	CHECK(r.final_rc == 0 && r.last_before == 299, "adhoora sample mila ya aakhri sample galat\n");
	CHECK(r.torn == 0 && r.viol == 0 && r.reconnects == 1 && r.got_after > 100, "recovery\n");
	return 0;
}

static int t_move(void)
{
	pid_t b = start_broker(B_MOVE, 2200);
	int rfd; pid_t a = start_app(&rfd, 1800, 3000);
	struct cres r;
	CHECK(app_result(a, rfd, &r), "app ka result nahi\n");
	int st; waitpid(b, &st, 0);
	printf("    ring badla: moves %u, reconnect %u, DISCONT %" PRIu64 ", naye ring se %" PRIu64 " samples, gap %" PRIu64 " ms; broker exit %d\n",
	       r.moves, r.reconnects, r.discont, r.got_after, r.maxgap_ns / 1000000, WEXITSTATUS(st));
	CHECK(r.final_rc == 0 && r.moves == 1 && r.reconnects == 0 && r.discont == 1 && r.got_after > 100, "MOVED pe app nahi gayi\n");
	CHECK(r.viol == 0 && r.torn == 0, "data galat\n");
	CHECK(WIFEXITED(st) && WEXITSTATUS(st) == 0, "purane ring ke reader page free nahi hue\n");
	return 0;
}

static int t_close(void)
{
	pid_t b = start_broker(B_CLOSE, 0);
	int rfd; pid_t a = start_app(&rfd, 3000, 3000);
	struct cres r;
	CHECK(app_result(a, rfd, &r), "app ka result nahi\n");
	kill_wait(b);
	printf("    node hataya: app ko %d (EPIPE = %d), reconnect %u\n", r.final_rc, -EPIPE, r.reconnects);
	CHECK(r.final_rc == -EPIPE && r.reconnects == 0, "EPIPE nahi mila ya bekaar reconnect\n");
	return 0;
}

static int t_gone(void)
{
	pid_t b = start_broker(B_NORMAL, 0);
	int rfd; pid_t a = start_app(&rfd, 5000, 800);
	msleep(500);
	uint64_t tk = zl_now_ns();
	kill_wait(b);                          /* koi naya broker nahi */
	struct cres r;
	CHECK(app_result(a, rfd, &r), "app ka result nahi\n");
	uint64_t ms = (r.t_fatal_ns - tk) / 1000000;
	printf("    broker wapas nahi aaya: app ko %d (ENOTCONN = %d) %" PRIu64 " ms baad, fd leak %s\n",
	       r.final_rc, -ENOTCONN, ms, r.fd_ok ? "nahi" : "HAI");
	CHECK(r.final_rc == -ENOTCONN, "ENOTCONN nahi\n");
	CHECK(ms < 2000, "app bahut der tak atki\n");
	CHECK(r.fd_ok, "fd leak\n");
	return 0;
}

static int t_many(void)
{
	pid_t b1 = start_broker(B_NORMAL, 0);
	int rfd[4]; pid_t a[4];
	for (int i = 0; i < 4; i++) a[i] = start_app(&rfd[i], 2500, 3000);
	msleep(800);
	kill_wait(b1);
	msleep(200);
	pid_t b2 = start_broker(B_NORMAL, 0);
	int ok = 0;
	for (int i = 0; i < 4; i++) {
		struct cres r;
		if (app_result(a[i], rfd[i], &r) && r.final_rc == 0 && r.reconnects == 1 && r.got_after > 100 && !r.viol && !r.torn) ok++;
	}
	kill_wait(b2);
	printf("    4 apps mein se %d wapas judi\n", ok);
	CHECK(ok == 4, "sab apps wapas nahi judi\n");
	return 0;
}

int main(void)
{
	setvbuf(stdout, NULL, _IOLBF, 0);
	signal(SIGPIPE, SIG_IGN);
	printf("zl-ring-crash-test\n");
	result("broker (producer) kill -9 + naya broker: app khud wapas judi, DISCONT ek baar, data sahi", t_restart());
	result("producer beech write mein mara: adhoora sample kabhi nahi mila", t_midwrite());
	result("producer ne naya ring banaya (MOVED): app bina reconnect naye ring pe", t_move());
	result("node jaan bujh ke hataya: app ko EPIPE, reconnect nahi", t_close());
	result("broker wapas nahi aaya: app ko ENOTCONN, atki nahi, fd leak nahi", t_gone());
	result("4 apps ek saath: sab broker restart ke baad wapas", t_many());
	unlink(SOCK);
	printf("%s: %d fail\n", fails ? "FAIL" : "PASS", fails);
	return fails;
}
