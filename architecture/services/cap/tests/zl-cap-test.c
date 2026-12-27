/* zl-cap-test: zl-capd + zl-ring server ke saath ijazat ke tokens ka test (Layer 9, ring M5).
 * Root chahiye (apps alag uid pe setuid se). zl-capd alag process, broker (zl-ring server +
 * producer) is process ke threads, har app alag process. Exit code = FAIL ki ginti.
 */
#define _GNU_SOURCE
#include "zl_cap.h"
#include "zl_ring_hot.h"
#include "zl_ring_ctl.h"
#include <dirent.h>
#include <grp.h>
#include <inttypes.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/socket.h>
#include <sys/wait.h>

static const char *APP = "/tmp/zl-cap-test-app.sock", *VER = "/tmp/zl-cap-test-verify.sock";
static const char *RING = "/tmp/zl-cap-test-ring.sock", *CONF = "/tmp/zl-cap-test.conf", *STATUS = "/tmp/zl-cap-test.status";
static int fails;
static struct zl_ring_server *srv;
static struct zl_cap_verifier *ver;
static struct zl_ring *r_mic, *r_gyro, *r_accel;
static _Atomic int stop_all;
static _Atomic uint64_t revoke_seen_ns;

#define CHECK(c, ...) do { if (!(c)) { printf("    FAIL: " __VA_ARGS__); printf("  (line %d)\n", __LINE__); return 1; } } while (0)
static void result(const char *name, int bad) { printf("%s %s\n", bad ? "FAIL" : "PASS", name); fails += bad; fflush(stdout); }
static void msleep(int ms) { struct timespec ts = { ms / 1000, (long)(ms % 1000) * 1000000L }; nanosleep(&ts, NULL); }

static void *broker_thread(void *a)
{
	(void)a;
	while (!stop_all) {
		zl_ring_server_run_once(srv, 5);
		uid_t uid; char node[64];
		while (zl_cap_verifier_next_revoke(ver, &uid, node, sizeof node) == 1) {   /* zl-capd ne ijazat waapas li */
			zl_ring_server_revoke(srv, uid, node);
			revoke_seen_ns = zl_now_ns();
		}
	}
	return NULL;
}

static void *producer_thread(void *a)
{
	(void)a;
	uint64_t v = 0;
	while (!stop_all) {
		zl_ring_push(r_mic, &v, 8, zl_now_ns(), (uint32_t)v, 0);
		zl_ring_push(r_gyro, &v, 8, zl_now_ns(), (uint32_t)v, 0);
		zl_ring_push(r_accel, &v, 8, zl_now_ns(), (uint32_t)v, 0);
		v++; msleep(1);
	}
	return NULL;
}

static struct zl_ring *mk(void)
{
	struct zl_ring_params p = { .slot_payload = 8, .slot_count = 256, .flags = ZL_RING_NO_MLOCK };
	struct zl_ring *r;
	if (zl_ring_create(&p, &r)) exit(99);
	return r;
}

static int as_uid(uid_t uid, int (*f)(void *), void *arg)
{
	pid_t p = fork();
	if (p == 0) {
		if (setgroups(0, NULL) || setgid(uid) || setuid(uid)) _exit(90);
		_exit(f(arg));
	}
	int st; waitpid(p, &st, 0);
	return WIFEXITED(st) ? WEXITSTATUS(st) : 100 + WTERMSIG(st);
}

/* token (ya -1) ke saath stream kholo; 0 ya -errno, reason mein server ki line */
static int open_with(const char *node, uint32_t rate, int tok, struct zl_ring_client **cc, struct zl_ring_reader **rd, char *why)
{
	struct zl_ring_client *c;
	int e = zl_ring_client_connect(RING, "cap-app", 1000, &c);
	if (e) return e;
	struct zl_open_opts o = { .rate_hz = rate, .cap_token_fd = tok };
	struct zl_stream_info info;
	e = zl_ring_client_open(c, node, &o, rd, &info, why, 160);
	if (e || !cc) { if (!e) zl_ring_client_close_stream(c, info.stream_id, *rd); zl_ring_client_destroy(c); return e; }
	*cc = c;
	return 0;
}

static int req(const char *node, uint32_t rate, int *tok, char *why)
{
	struct zl_cap_grant g;
	return zl_cap_request(APP, node, 0, rate, tok, &g, why, 160);
}

/* ---------------- tests ---------------- */

static int a_ok(void *a)
{
	(void)a;
	int tok; char why[160];
	if (req("/hw/mic", 0, &tok, why)) return 2;
	struct zl_stream_opts o = { .open = { .cap_token_fd = tok }, .client_name = "mic-app", .check_ms = 10 };
	struct zl_stream *s;
	if (zl_stream_open(RING, "/hw/mic", &o, &s)) return 3;
	close(tok);                              /* stream khul gaya, token ab chhod sakte hain */
	struct zl_sample_hdr h; uint64_t v; int got = 0;
	while (got < 200) {
		int k = zl_stream_pop(s, &h, &v, 8);
		if (k == -EAGAIN) { if (zl_stream_wait(s, zl_now_ns() + 2000000000ull) == -ETIMEDOUT) return 4; continue; }
		if (k != 8) return 5;
		got++;
	}
	zl_stream_close(s);
	return 0;
}

static int a_denials(void *a)
{
	(void)a;
	char why[160]; int tok, e;
	struct zl_ring_reader *rd;
	/* token ke bina */
	if ((e = open_with("/hw/mic", 0, -1, NULL, &rd, why)) != -EPERM || !strstr(why, "token chahiye")) return 2;
	/* nakli token: apna socketpair, aur pipe */
	int sp[2]; if (socketpair(AF_UNIX, SOCK_SEQPACKET, 0, sp)) return 3;
	if ((e = open_with("/hw/mic", 0, sp[0], NULL, &rd, why)) != -EPERM || !strstr(why, "token")) return 4;
	int pp[2]; if (pipe(pp)) return 5;
	if (open_with("/hw/mic", 0, pp[0], NULL, &rd, why) != -EPERM) return 6;
	close(sp[0]); close(sp[1]); close(pp[0]); close(pp[1]);
	/* galat node: mic ka token gyro pe */
	if (req("/hw/mic", 0, &tok, why)) return 7;
	if (open_with("/hw/gyro", 0, tok, NULL, &rd, why) != -EPERM) return 8;
	close(tok);
	/* rate: gyro 100 Hz tak */
	if (req("/hw/gyro", 1000, &tok, why) != -ERANGE) return 9;
	if (req("/hw/gyro", 0, &tok, why)) return 10;
	if (open_with("/hw/gyro", 1000, tok, NULL, &rd, why) != -ERANGE) return 11;
	if (open_with("/hw/gyro", 100, tok, NULL, &rd, why)) return 12;
	close(tok);
	/* app socket se revoke nahi kar sakte; verify socket pe uid 1000 mana */
	int n; if (zl_cap_revoke(APP, 1000, "/hw/mic", &n) != -EPERM) return 13;
	struct zl_cap_verifier *v;
	if (zl_cap_verifier_connect(VER, &v) != -EACCES) return 14;
	return 0;
}

static int a_nogrant(void *a)
{
	(void)a;
	int tok; char why[160];
	if (req("/hw/mic", 0, &tok, why) != -EPERM || !strstr(why, "haan nahi")) return 2;
	return 0;
}

static int a_wildcard(void *a)
{
	(void)a;
	int tok; char why[160]; struct zl_ring_reader *rd;
	if (req("/hw/sensors/accel", 0, &tok, why)) return 2;
	if (open_with("/hw/sensors/accel", 0, tok, NULL, &rd, why)) return 3;
	close(tok);
	if (req("/hw/mic", 0, &tok, why) != -EPERM) return 4;
	return 0;
}

/* chori: uid 1000 ka token uid 1001 use kare */
static int steal_pair[2];
static int a_giver(void *a) { (void)a; int tok; char why[160]; if (req("/hw/mic", 0, &tok, why)) return 2;
	char x = 1; struct iovec iov = { &x, 1 }; union { char b[CMSG_SPACE(sizeof(int))]; struct cmsghdr h; } cb;
	struct msghdr mh = { .msg_iov = &iov, .msg_iovlen = 1, .msg_control = cb.b, .msg_controllen = sizeof cb.b };
	struct cmsghdr *c = CMSG_FIRSTHDR(&mh); c->cmsg_level = SOL_SOCKET; c->cmsg_type = SCM_RIGHTS; c->cmsg_len = CMSG_LEN(sizeof(int));
	memcpy(CMSG_DATA(c), &tok, sizeof(int));
	return sendmsg(steal_pair[0], &mh, 0) == 1 ? 0 : 3; }
static int a_thief(void *a) { (void)a; char x; struct iovec iov = { &x, 1 }; union { char b[CMSG_SPACE(sizeof(int))]; struct cmsghdr h; } cb;
	struct msghdr mh = { .msg_iov = &iov, .msg_iovlen = 1, .msg_control = cb.b, .msg_controllen = sizeof cb.b };
	if (recvmsg(steal_pair[1], &mh, 0) != 1) return 2;
	int tok; memcpy(&tok, CMSG_DATA(CMSG_FIRSTHDR(&mh)), sizeof(int));
	char why[160]; struct zl_ring_reader *rd;
	int e = open_with("/hw/mic", 0, tok, NULL, &rd, why);
	return e == -EPERM && strstr(why, "kisi aur") ? 0 : 3; }

static int t_steal(void)
{
	if (socketpair(AF_UNIX, SOCK_DGRAM, 0, steal_pair)) return 1;
	CHECK(as_uid(1000, a_giver, NULL) == 0, "uid 1000 ko token nahi mila\n");
	int r = as_uid(1001, a_thief, NULL);
	close(steal_pair[0]); close(steal_pair[1]);
	CHECK(r == 0, "chori ka token chal gaya (step %d)\n", r);
	return 0;
}

/* muddat (1 s) aur revoke: chalte stream ka band hona, aur kitni der mein */
struct live { uid_t uid; const char *node; int pipe_w; };
static int a_live(void *a)
{
	struct live *L = a;
	int tok; char why[160];
	if (req(L->node, 0, &tok, why)) return 2;
	struct zl_stream_opts o = { .open = { .cap_token_fd = tok }, .check_ms = 10 };
	struct zl_stream *s;
	if (zl_stream_open(RING, L->node, &o, &s)) return 3;
	char x = 1; if (write(L->pipe_w, &x, 1) < 0) return 4;    /* parent ko: stream chal raha */
	struct zl_sample_hdr h; uint64_t v; uint64_t got = 0;
	int rc;
	for (;;) {
		int k = zl_stream_pop(s, &h, &v, 8);
		if (k == 8) { got++; continue; }
		if (k == -EAGAIN) { k = zl_stream_wait(s, zl_now_ns() + 3000000000ull); if (k == 0 || k == -ETIMEDOUT) { if (k == -ETIMEDOUT) { rc = 5; break; } continue; } }
		rc = k == -EPERM ? 0 : 6;
		break;
	}
	uint64_t t = zl_now_ns();
	if (write(L->pipe_w, &t, 8) < 0) return 7;
	/* usi token se dobara kholna */
	struct zl_ring_reader *rd;
	int e = open_with(L->node, 0, tok, NULL, &rd, why);
	int32_t e32 = e; if (write(L->pipe_w, &e32, 4) < 0) return 8;
	zl_stream_close(s);
	return got > 50 ? rc : 9;
}

static int t_live(uid_t uid, const char *node, int do_revoke, uint64_t *ms_out, int *reopen)
{
	int pp[2]; if (pipe(pp)) return 1;
	struct live L = { uid, node, pp[1] };
	pid_t p = fork();
	if (p == 0) { if (setgroups(0, NULL) || setgid(uid) || setuid(uid)) _exit(90); _exit(a_live(&L)); }
	char x; CHECK(read(pp[0], &x, 1) == 1, "app ne stream nahi khola\n");
	uint64_t t0 = zl_now_ns();
	msleep(200);
	if (do_revoke) { int n = 0; t0 = zl_now_ns(); CHECK(zl_cap_revoke(VER, uid, node, &n) == 0 && n >= 1, "revoke\n"); }
	uint64_t t1; int32_t e32;
	CHECK(read(pp[0], &t1, 8) == 8 && read(pp[0], &e32, 4) == 4, "app se result nahi\n");
	int st; waitpid(p, &st, 0);
	CHECK(WIFEXITED(st) && WEXITSTATUS(st) == 0, "app step %d\n", WEXITSTATUS(st));
	*ms_out = (t1 - t0) / 1000000; *reopen = e32;
	close(pp[0]); close(pp[1]);
	return 0;
}

static int t_expiry(void)
{
	uint64_t ms; int reopen;
	if (t_live(1003, "/hw/mic", 0, &ms, &reopen)) return 1;
	printf("    1 s muddat wala token: stream %" PRIu64 " ms baad band (app ko EPERM), usi token se dobara: %d (EKEYEXPIRED = %d)\n", ms, reopen, -EKEYEXPIRED);
	CHECK(ms >= 900 && ms < 1500, "muddat ka samay galat\n");
	CHECK(reopen == -EKEYEXPIRED, "purana token dobara chala\n");
	return 0;
}

static int t_revoke(void)
{
	uint64_t ms; int reopen;
	if (t_live(1000, "/hw/mic", 1, &ms, &reopen)) return 1;
	printf("    revoke ke %" PRIu64 " ms baad app ka stream band, usi token se dobara: %d (EKEYREVOKED = %d)\n", ms, reopen, -EKEYREVOKED);
	CHECK(ms < 100, "revoke mein 100 ms se zyada\n");
	CHECK(reopen == -EKEYREVOKED, "revoke ke baad token chala\n");
	CHECK(as_uid(1000, a_nogrant, NULL) == 0, "revoke ke baad naya token mil gaya\n");
	return 0;
}

static int count_pid_fds(pid_t p)
{
	char path[64]; snprintf(path, sizeof path, "/proc/%d/fd", p);
	DIR *d = opendir(path); int n = 0;
	if (!d) return -1;
	while (readdir(d)) n++;
	closedir(d);
	return n - 2;
}

static int status_tokens(void)
{
	FILE *f = fopen(STATUS, "r"); int n = -1; char l[256];
	if (!f) return -1;
	while (fgets(l, sizeof l, f)) n++;
	fclose(f);
	return n;
}

int main(void)
{
	setvbuf(stdout, NULL, _IOLBF, 0);
	signal(SIGPIPE, SIG_IGN);
	if (geteuid() != 0) { printf("zl-cap-test: root chahiye (apps alag uid pe)\n"); return 0; }
	FILE *f = fopen(CONF, "w");
	fprintf(f, "# test grants\ngrant uid=1000 node=/hw/mic max_rate=48000\ngrant uid=1000 node=/hw/gyro max_rate=100\n"
	           "grant uid=1002 node=/hw/sensors/* max_rate=200\ngrant uid=1003 node=/hw/mic expires_s=1\n"
	           "grant uid=1004 bekaar=line\nverifier uid=0\n");
	fclose(f);
	pid_t capd = fork();
	if (capd == 0) {
		char *av[] = { "zl-capd", "--config", (char *)CONF, "--app-sock", (char *)APP, "--verify-sock", (char *)VER,
		               "--verify-mode", "0666", "--status", (char *)STATUS, NULL };
		_exit(zl_capd_main(11, av));
	}
	for (int i = 0; i < 200 && zl_cap_verifier_connect(VER, &ver); i++) msleep(10);
	if (!ver) { printf("zl-capd nahi chala\n"); return 99; }
	r_mic = mk(); r_gyro = mk(); r_accel = mk();
	struct zl_ring_server_opts so = { .path = RING, .name = "cap-broker", .authorize = zl_cap_ring_authorize, .auth_ctx = ver };
	if (zl_ring_server_create(&so, &srv)) return 98;
	struct zl_node_policy tok = { .any = 1, .require_token = 1 };
	zl_ring_server_add_node(srv, "/hw/mic", r_mic, 48000, &tok);
	zl_ring_server_add_node(srv, "/hw/gyro", r_gyro, 1000, &tok);
	zl_ring_server_add_node(srv, "/hw/sensors/accel", r_accel, 200, &tok);
	pthread_t tb, tp;
	pthread_create(&tb, NULL, broker_thread, NULL);
	pthread_create(&tp, NULL, producer_thread, NULL);
	msleep(50);
	int fd0 = count_pid_fds(capd);

	result("sahi token: uid 1000 ko /hw/mic ka token, stream chala (200 samples)", as_uid(1000, a_ok, NULL) != 0);
	result("mana: token ke bina, nakli token (socketpair, pipe), galat node, zyada rate, app se revoke, verify socket pe app", as_uid(1000, a_denials, NULL) != 0);
	result("bina grant (uid 1001): token nahi milta", as_uid(1001, a_nogrant, NULL) != 0);
	result("folder grant (/hw/sensors/*): andar ka node ok, bahar ka mana", as_uid(1002, a_wildcard, NULL) != 0);
	result("chori ka token (uid 1000 se uid 1001): mana", t_steal());
	result("muddat wala token: 1 s baad chalta stream band, dobara EKEYEXPIRED", t_expiry());
	result("revoke: chalta stream turant band, token EKEYREVOKED, naya token nahi", t_revoke());

	msleep(100);
	int fd1 = count_pid_fds(capd), nt = status_tokens();
	printf("    zl-capd fds: %d -> %d, bache tokens (status file): %d\n", fd0, fd1, nt);
	result("apps chali gayi to zl-capd ne unke tokens chhode (fd leak 0)", !(fd1 == fd0 && nt == 0));

	stop_all = 1;
	pthread_join(tb, NULL); pthread_join(tp, NULL);
	zl_ring_server_destroy(srv);
	zl_cap_verifier_close(ver);
	kill(capd, SIGKILL); waitpid(capd, NULL, 0);
	unlink(APP); unlink(VER); unlink(CONF); unlink(STATUS);
	printf("%s: %d fail\n", fails ? "FAIL" : "PASS", fails);
	return fails;
}
