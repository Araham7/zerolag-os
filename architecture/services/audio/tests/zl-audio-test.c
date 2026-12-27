/* zl-audio-test: zl-audiod (mic + apps -> speaker) ka test. zl-capd, zl-hwd (sim mic, 1 kHz tone) aur zl-audiod
 * alag processes; test /audio/out (monitor) padhta hai aur zl-audiod ki halat file. Exit code = FAIL ginti.
 */
#define _GNU_SOURCE
#include "zl_hw.h"
#include "zl_cap.h"
#include "zl_ring_hot.h"
#include "zl_ring_ctl.h"
#include "zl_audio.h"
#include "zl_admit.h"
#include <math.h>
#include <pthread.h>
#include <errno.h>
#include <inttypes.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>

int zl_audiod_main(int argc, char **argv);
#define F_SILENCE 0x4000

static const char *HW = "/tmp/zl-at-hw.sock", *NODES = "/tmp/zl-at.nodes", *MAP = "/tmp/zl-at.toml";
static const char *APP = "/tmp/zl-at-cap.sock", *VER = "/tmp/zl-at-capv.sock", *CONF = "/tmp/zl-at-caps.conf";
static const char *ADM = "/tmp/zl-at-admit.sock", *ADMST = "/tmp/zl-at-admit.status";
static const char *OUT = "/tmp/zl-at-audio.sock", *ST = "/tmp/zl-at-audio.status", *PLAY = "/tmp/zl-at-play.sock";
static int fails;
static pid_t capd, hwd, aud;
static char cpu_arg[8] = "-1", fifo_arg[8] = "0", prefill_arg[8] = "2", chan_arg[4] = "1";
static int mic_cpu = -1, emu;   /* emu: QEMU TCG, latency/xrun sirf naapo, jaancho mat */

#define CHECK(c, ...) do { if (!(c)) { printf("    FAIL: " __VA_ARGS__); printf("  (line %d)\n", __LINE__); return 1; } } while (0)
static void result(const char *name, int bad) { printf("%s %s\n", bad ? "FAIL" : "PASS", name); fails += bad; fflush(stdout); }
static void msleep(int ms) { struct timespec ts = { ms / 1000, (long)(ms % 1000) * 1000000L }; nanosleep(&ts, NULL); }

static pid_t start_hwd(void)
{
	pid_t p = fork();
	if (!p) {
		char *av[] = { "zl-hwd", "--map", (char *)MAP, "--sock", (char *)HW, "--cap-verify-sock", (char *)VER, "--nodes", (char *)NODES, "--no-mlock", NULL };
		_exit(zl_hwd_main(10, av));
	}
	for (int i = 0; i < 300 && access(HW, F_OK); i++) msleep(10);
	return p;
}

static const char *admit_rt = "0";
static pid_t start_aud_mic(const char *gain, const char *cap_sock, const char *mic)
{
	unlink(ST);
	pid_t p = fork();
	if (!p) {
		char *av[] = { "zl-audiod", "--hw-sock", (char *)HW, "--cap-sock", (char *)cap_sock, "--out-sock", (char *)OUT, "--status", (char *)ST,
		               "--gain-db", (char *)gain, "--cpu", cpu_arg, "--fifo", fifo_arg, "--prefill", prefill_arg, "--play-sock", (char *)PLAY,
		               "--mic", (char *)mic, "--admit-runtime-us", (char *)admit_rt, "--admit-sock", (char *)ADM, "--channels", chan_arg, "--no-mlock", NULL };
		_exit(zl_audiod_main(28, av));
	}
	for (int i = 0; i < 300 && access(ST, F_OK); i++) msleep(10);
	return p;
}
static int stop(pid_t *p, int sig);
static long long stv(const char *key);
static int stline(const char *key, char *out, size_t cap);
struct cap { int n, real, silence, disc, ts_bad, peak, cross, clip; uint64_t first_real_ns; };
static int capture(int ms, struct cap *c);
static pid_t start_aud(const char *gain, const char *cap_sock) { return start_aud_mic(gain, cap_sock, "/hw/mic/0"); }

/* ---- app (libzl-audio) jo ek tone bajata hai, apne thread mein ---- */
struct player { pthread_t t; struct zl_audio_play *p; double hz, amp, ampr; int ch; _Atomic int stop; int err; long blocks; };
static void *player_run(void *arg)
{
	struct player *pl = arg; int16_t b[2 * ZL_AUDIO_FRAMES]; double ph = 0, d = 2 * M_PI * pl->hz / 48000.0;
	while (!pl->stop) {
		for (int k = 0; k < ZL_AUDIO_FRAMES; k++) {
			double s = sin(ph); ph += d;
			if (pl->ch == 1) b[k] = (int16_t)lrint(pl->amp * s);
			else { b[2 * k] = (int16_t)lrint(pl->amp * s); b[2 * k + 1] = (int16_t)lrint(pl->ampr * s); }
		}
		ph = fmod(ph, 2 * M_PI);
		int e = zl_audio_play_write(pl->p, b, 200);
		if (e == -EAGAIN) continue;
		if (e) { pl->err = e; break; }
		pl->blocks++;
	}
	return NULL;
}
/* stereo: amp = L, ampr = R */
static int player_start_ch(struct player *pl, const char *name, double hz, double amp, double ampr, int ch, uint32_t slots)
{
	memset(pl, 0, sizeof *pl); pl->hz = hz; pl->amp = amp; pl->ampr = ampr; pl->ch = ch;
	char why[160]; int e = zl_audio_play_open_ch(PLAY, name, slots, ch, &pl->p, why, sizeof why);
	if (e) { printf("    play open: %s %s\n", strerror(-e), why); return e; }
	pthread_create(&pl->t, NULL, player_run, pl);
	return 0;
}
static int player_start(struct player *pl, const char *name, double hz, double amp, uint32_t slots)
{
	return player_start_ch(pl, name, hz, amp, amp, 1, slots);
}
static void player_stop(struct player *pl) { if (!pl->p) return; pl->stop = 1; pthread_join(pl->t, NULL); zl_audio_play_close(pl->p); pl->p = NULL; }
/* "app ID NAME STATE played P underruns U queued_ms Q" se pehli app ke underruns */
static long long app_field(const char *field)
{
	char l[200]; if (stline("app", l, sizeof l)) return -1;
	char *f = strstr(l, field); return f ? atoll(f + strlen(field) + 1) : -1;
}

/* halat file har 500 ms likhi jaati hai: "apps" == n hone tak ruko */
static long long wait_apps(long long n, int ms)
{
	long long a = -1;
	for (int i = 0; i < ms / 20; i++) { if ((a = stv("apps")) == n) break; msleep(20); }
	return a;
}

static int t_app_only(void)
{
	stop(&aud, SIGTERM);
	aud = start_aud_mic("0", APP, "none");
	struct player pl; CHECK(player_start(&pl, "tone440", 440, 16384, 8) == 0, "app nahi judi\n");
	msleep(300);
	struct cap c; CHECK(capture(1000, &c) == 0, "monitor\n");
	double hz = c.real ? c.cross / 2.0 / (c.real * 0.001) : 0;
	long long ur = app_field("underruns"), q = app_field("queued_ms"), apps = stv("apps");
	printf("    mic band, ek app (440 Hz, 16384, buffer 8 ms): 1 s mein %d asli blocks, %d chup, peak %d, tone %.0f Hz, app underruns %lld, queued %lld ms, ts drop/dup %d\n",
	       c.real, c.silence, c.peak, hz, ur, q, c.ts_bad);
	player_stop(&pl);
	CHECK(apps == 1 && c.real > 900 && (emu || (c.silence == 0 && ur == 0 && c.ts_bad == 0)), "app ki awaaz poori nahi\n");
	CHECK(c.peak >= 16380 && c.peak <= 16390 && hz > 435 && hz < 445, "app ka tone/peak galat\n");
	return 0;
}

static int t_app_volume(void)
{
	/* aud abhi "--mic none" wala (t_app_only se) */
	struct player pl; CHECK(player_start(&pl, "vol", 440, 16384, 8) == 0, "app\n");
	msleep(300);
	struct cap c[4]; char l[200] = "";
	CHECK(zl_audio_play_volume(pl.p, -6) == 0, "volume\n"); msleep(100); capture(300, &c[0]);
	zl_audio_play_volume(pl.p, -20); msleep(100); capture(300, &c[1]);
	zl_audio_play_volume(pl.p, -100); msleep(100); capture(300, &c[2]);
	msleep(500); stline("app", l, sizeof l);
	unsigned id = 0; sscanf(l, "%u", &id);
	int e = zl_audio_volume_by_id(PLAY, id, 0), e2 = zl_audio_volume_by_id(PLAY, 999, 0);
	msleep(100); capture(300, &c[3]);
	player_stop(&pl);
	printf("    16384 ka tone: -6 dB peak %d (8211), -20 dB %d (1638), mute %d, id %u se 0 dB (doosre connection se): %s, peak %d; anjaan id: %s\n",
	       c[0].peak, c[1].peak, c[2].peak, id, e ? strerror(-e) : "OK", c[3].peak, e2 ? strerror(-e2) : "OK (galat)");
	printf("    halat: \"app %s\"\n", l);
	CHECK(abs(c[0].peak - 8211) < 40 && abs(c[1].peak - 1638) < 20 && c[2].peak == 0 && !e && e2 == -ENOENT && c[3].peak >= 16380, "volume\n");
	CHECK(strstr(l, "gain_db -100.0"), "halat mein gain_db nahi\n");
	return 0;
}

static int t_app_mix(void)
{
	stop(&aud, SIGTERM);
	aud = start_aud("-6", APP);                       /* mic 1 kHz, -6 dB = peak 4106 */
	msleep(600);
	struct player pl; CHECK(player_start(&pl, "tone440", 440, 8000, 16) == 0, "app nahi judi\n");
	msleep(300);
	struct cap c; CHECK(capture(500, &c) == 0, "monitor\n");
	long long mixed = stv("mixed"), played = stv("played");
	printf("    mic (peak 4106) + app (440 Hz, 8000): peak %d (akele mic se zyada, 12106 se kam), mixed %lld, mic played %lld, ts drop/dup %d\n",
	       c.peak, mixed, played, c.ts_bad);
	player_stop(&pl);
	CHECK(c.peak > 9000 && c.peak <= 12110 && mixed > 300 && played > 300 && (emu || c.ts_bad == 0), "mix galat\n");
	return 0;
}

static int t_apps_limiter(void)
{
	stop(&aud, SIGTERM);
	aud = start_aud_mic("0", APP, "none");
	struct player a, b;
	CHECK(player_start(&a, "loud1", 440, 30000, 16) == 0 && player_start(&b, "loud2", 660, 30000, 16) == 0, "apps nahi judi\n");
	msleep(300);
	struct cap c; CHECK(capture(500, &c) == 0, "monitor\n");
	long long lim = stv("limited"), apps = stv("apps");
	printf("    do apps 30000 + 30000 (jod 60000 tak): peak %d (limit 0.9 = 29490), clip %d, limiter blocks %lld, apps %lld\n", c.peak, c.clip, lim, apps);
	player_stop(&a); player_stop(&b);
	CHECK(apps == 2 && c.peak <= 29490 && c.peak > 25000 && c.clip == 0 && lim > 0, "limiter\n");
	return 0;
}

static int t_app_kill(void)
{
	pid_t k = fork();
	if (!k) {                                          /* alag process: app jo crash hogi */
		struct player pl; if (player_start(&pl, "crashy", 440, 8000, 16)) _exit(1);
		for (;;) pause();
	}
	long long a1 = wait_apps(1, 1500);                /* halat file 500 ms pe likhi jaati hai */
	kill(k, SIGKILL); waitpid(k, NULL, 0);
	uint64_t t0 = zl_now_ns();
	long long a2 = wait_apps(0, 2000);
	uint64_t ms = (zl_now_ns() - t0) / 1000000;      /* halat file 500 ms pe likhi jaati hai: itni der tak upar */
	struct player pl; int again = player_start(&pl, "naya", 440, 8000, 16);
	long long a3 = wait_apps(1, 1500);
	player_stop(&pl);
	wait_apps(0, 1500);
	printf("    app kill -9: apps %lld -> %lld (%" PRIu64 " ms mein dikha), zl-audiod zinda %s, nayi app judi %s (apps %lld)\n",
	       a1, a2, ms, kill(aud, 0) ? "nahi" : "haan", again ? "nahi" : "haan", a3);
	CHECK(a1 == 1 && a2 == 0 && kill(aud, 0) == 0 && !again && a3 == 1, "app crash\n");
	return 0;
}

static int t_app_full(void)
{
	struct zl_audio_play *p[ZL_AUDIO_MAX_APPS + 1]; int ok = 0, e9; char why[160] = "";
	long long ref0 = stv("apps_refused");
	for (int i = 0; i < ZL_AUDIO_MAX_APPS; i++) ok += zl_audio_play_open(PLAY, "chup", 8, &p[i], NULL, 0) == 0;
	e9 = zl_audio_play_open(PLAY, "nauvi", 8, &p[ZL_AUDIO_MAX_APPS], why, sizeof why);
	long long apps = wait_apps(ZL_AUDIO_MAX_APPS, 1500), ref = stv("apps_refused") - ref0;
	for (int i = 0; i < ok; i++) zl_audio_play_close(p[i]);
	if (!e9) zl_audio_play_close(p[ZL_AUDIO_MAX_APPS]);
	long long after = wait_apps(0, 1500);
	printf("    %d apps judi, nauvi: %s (\"%s\"), apps %lld, mana %lld, sab band karke apps %lld\n", ok, strerror(-e9), why, apps, ref, after);
	CHECK(ok == ZL_AUDIO_MAX_APPS && e9 == -EBUSY && apps == ZL_AUDIO_MAX_APPS && ref == 1 && after == 0, "8 ki seema\n");
	return 0;
}

static int t_bad_ring(void)
{
	/* format galat ring (VEC3) bhejo: zl_ring_attach mana kare, crash nahi */
	struct zl_ring_params rp = { .name = "galat", .slot_payload = 16, .slot_count = 8, .policy = ZL_POLICY_DROP_NEWEST,
	                             .sample_format = ZL_FMT_VEC3_F32, .flags = ZL_RING_NO_MLOCK };
	struct zl_ring *r; int pfd; uint32_t idx;
	CHECK(zl_ring_create(&rp, &r) == 0 && zl_ring_reader_alloc(r, ZL_RD_RELIABLE, &pfd, &idx) == 0, "ring\n");
	int fd = socket(AF_UNIX, SOCK_SEQPACKET, 0);
	struct sockaddr_un a = { .sun_family = AF_UNIX }; snprintf(a.sun_path, sizeof a.sun_path, "%s", PLAY);
	CHECK(connect(fd, (struct sockaddr *)&a, sizeof a) == 0, "connect\n");
	int fds[2] = { zl_ring_data_fd(r), pfd }; char cb[CMSG_SPACE(sizeof fds)]; memset(cb, 0, sizeof cb);
	struct iovec iov = { "PLAY name=galat", 15 };
	struct msghdr mh = { .msg_iov = &iov, .msg_iovlen = 1, .msg_control = cb, .msg_controllen = sizeof cb };
	struct cmsghdr *cm = CMSG_FIRSTHDR(&mh); cm->cmsg_level = SOL_SOCKET; cm->cmsg_type = SCM_RIGHTS; cm->cmsg_len = CMSG_LEN(sizeof fds);
	memcpy(CMSG_DATA(cm), fds, sizeof fds);
	sendmsg(fd, &mh, 0);
	char rep[160] = ""; ssize_t n = recv(fd, rep, sizeof rep - 1, 0); if (n > 0) rep[n] = 0;
	close(fd); close(pfd); zl_ring_destroy(r);
	/* bina fds ke bhi */
	fd = socket(AF_UNIX, SOCK_SEQPACKET, 0); connect(fd, (struct sockaddr *)&a, sizeof a);
	send(fd, "PLAY", 4, 0); char rep2[160] = ""; n = recv(fd, rep2, sizeof rep2 - 1, 0); if (n > 0) rep2[n] = 0; close(fd);
	msleep(100);
	printf("    galat format ring: \"%s\"; bina fds: \"%s\"; zl-audiod zinda %s, apps %lld\n", rep, rep2, kill(aud, 0) ? "nahi" : "haan", stv("apps"));
	CHECK(!strncmp(rep, "ERR why=bad", 11) && !strncmp(rep2, "ERR why=bad", 11) && kill(aud, 0) == 0 && stv("apps") == 0, "galat ring\n");
	return 0;
}

static pid_t start_admitd(const char *limit)
{
	unlink(ADM);
	pid_t p = fork();
	if (!p) {
		char *av[] = { "zl-admitd", "--rt-cpus", "2-3", "--sock", (char *)ADM, "--status", (char *)ADMST, "--hwmap", (char *)MAP,
		               "--thermal-dir", "/tmp/zl-at-koi-thermal-nahi", "--limit", (char *)limit, "--soft-limit", (char *)limit, NULL };
		_exit(zl_admitd_main(15, av));
	}
	for (int i = 0; i < 300 && access(ADM, F_OK); i++) msleep(10);
	return p;
}
/* zl-admitd ki LIST mein ye naam hai? */
static int admit_has(const char *name)
{
	int fd = zl_admit_connect(ADM); if (fd < 0) return -1;
	char b[4096] = ""; zl_admit_list(fd, b, sizeof b); close(fd);
	return strstr(b, name) != NULL;
}

static int t_admit_grant(void)
{
	pid_t ad = start_admitd("0.95");
	stop(&aud, SIGTERM); admit_rt = "200";
	aud = start_aud("-6", APP);
	msleep(1200);
	char rt[256] = ""; stline("rt", rt, sizeof rt);
	int has = admit_has("zl-audiod.speaker");
	long long played = stv("played");
	stop(&aud, SIGTERM);
	msleep(100);
	int gone = admit_has("zl-audiod.speaker") == 0;
	printf("    zl-admitd (hisaab, RT CPUs 2-3): rt \"%s\"; LIST mein contract %s, mic played %lld; zl-audiod band to contract %s\n",
	       rt, has == 1 ? "hai" : "nahi", played, gone ? "khatam" : "bacha");
	stop(&ad, SIGTERM);
	CHECK(strstr(rt, "contract id=") && (strstr(rt, "cpu=2") || strstr(rt, "cpu=3")) && has == 1 && played > (emu ? 500 : 900) && gone, "contract\n");
	return 0;
}

static int t_admit_deny(void)
{
	pid_t ad = start_admitd("0.1");                   /* 200/1000 = 0.2 fit nahi hoga */
	aud = start_aud("-6", APP);
	msleep(1200);
	char rt[256] = ""; stline("rt", rt, sizeof rt);
	long long played = stv("played");
	stop(&aud, SIGTERM); stop(&ad, SIGTERM);
	printf("    zl-admitd ne mana kiya: rt \"%.120s\"; phir bhi mic played %lld\n", rt, played);
	CHECK(strstr(rt, "DENY why=cpu") && played > (emu ? 500 : 900), "deny\n");
	return 0;
}

static int t_admit_none(void)
{
	unlink(ADM);
	aud = start_aud("-6", APP);
	msleep(1200);
	char rt[256] = ""; stline("rt", rt, sizeof rt);
	long long played = stv("played");
	printf("    zl-admitd hai hi nahi: rt \"%s\"; mic played %lld\n", rt, played);
	admit_rt = "0";
	CHECK(strstr(rt, "zl-admitd nahi") && played > (emu ? 500 : 900), "fallback\n");
	return 0;
}

/* stereo monitor padho: har channel ka peak, kitne frames mein L != R */
struct cap2 { int real, silence, peak_l, peak_r; long diff; };
static int capture2(int ms, struct cap2 *c)
{
	memset(c, 0, sizeof *c);
	struct zl_ring_client *cl; struct zl_ring_reader *rd; struct zl_stream_info in; char why[160];
	if (zl_ring_client_connect(OUT, "zl-audio-test", 1000, &cl)) return -1;
	struct zl_open_opts o = { 0 }; o.cap_token_fd = -1;
	int e = zl_ring_client_open(cl, "/audio/out", &o, &rd, &in, why, sizeof why);
	if (e) { zl_ring_client_destroy(cl); return e; }
	if (in.sample_format != ZL_FMT_PCM_S16_48K_1MS_STEREO) { e = -EPROTO; goto out; }
	uint64_t end = zl_now_ns() + (uint64_t)ms * 1000000ull;
	while (zl_now_ns() < end) {
		struct zl_sample_hdr h; struct zl_hw_pcm2 p;
		int l = zl_ring_pop(rd, &h, &p, sizeof p);
		if (l == -EAGAIN) { zl_ring_wait(rd, zl_now_ns() + 50000000ull); continue; }
		if (l != (int)sizeof p) { e = -EPROTO; break; }
		if (h.flags & F_SILENCE) { c->silence++; continue; }
		c->real++;
		for (int k = 0; k < ZL_HW_PCM_FRAMES; k++) {
			int a = p.s[2 * k], b = p.s[2 * k + 1];
			if (abs(a) > c->peak_l) c->peak_l = abs(a);
			if (abs(b) > c->peak_r) c->peak_r = abs(b);
			if (a != b) c->diff++;
		}
	}
out:
	zl_ring_client_close_stream(cl, in.stream_id, rd);
	zl_ring_client_destroy(cl);
	return e;
}

static int t_stereo(void)
{
	stop(&aud, SIGTERM);
	snprintf(chan_arg, sizeof chan_arg, "2");
	aud = start_aud_mic("0", APP, "none");
	long long ch = stv("channels");
	/* 1) stereo app, sirf baayan: daayan chup rehna chahiye */
	struct player pl; CHECK(player_start_ch(&pl, "left", 440, 16384, 0, 2, 8) == 0, "stereo app nahi judi\n");
	msleep(300); wait_apps(1, 2000); msleep(600);   /* halat file 500 ms pe */
	char al[200] = ""; stline("app", al, sizeof al);
	struct cap2 a; int e = capture2(1000, &a);
	player_stop(&pl); wait_apps(0, 3000);
	/* 2) mono app stereo speaker pe: dono taraf barabar */
	CHECK(player_start(&pl, "mono", 440, 8000, 8) == 0, "mono app nahi judi\n");
	msleep(300);
	struct cap2 m; int e2 = capture2(1000, &m);
	player_stop(&pl); wait_apps(0, 3000);
	stop(&aud, SIGTERM);
	/* 3) mic (mono) stereo pe: dono taraf barabar */
	aud = start_aud("-6", APP); msleep(500);
	struct cap2 mi; int e3 = capture2(1000, &mi);
	stop(&aud, SIGTERM);
	snprintf(chan_arg, sizeof chan_arg, "1");
	aud = start_aud("-6", APP);
	printf("    channels %lld; app \"%s\"\n    stereo app sirf L: %d blocks, peak L %d R %d\n"
	       "    mono app: %d blocks, peak L %d R %d, L != R %ld frames\n    mic: %d blocks, peak L %d R %d, L != R %ld frames\n",
	       ch, al, a.real, a.peak_l, a.peak_r, m.real, m.peak_l, m.peak_r, m.diff, mi.real, mi.peak_l, mi.peak_r, mi.diff);
	CHECK(ch == 2 && strstr(al, " ch 2") && !e && !e2 && !e3, "stereo out/app nahi\n");
	int lim = emu ? 500 : 900;
	CHECK(a.real > lim && a.peak_l >= 16380 && a.peak_l <= 16390 && a.peak_r == 0, "stereo app ka L/R galat\n");
	CHECK(m.real > lim && m.peak_l >= 7995 && m.peak_l <= 8005 && m.diff == 0, "mono app dono taraf barabar nahi\n");
	CHECK(mi.real > lim && mi.peak_l > 1000 && mi.diff == 0, "mic dono taraf barabar nahi\n");
	return 0;
}

static int stop(pid_t *p, int sig)
{
	if (!*p) return -1;
	kill(*p, sig); int st; waitpid(*p, &st, 0); *p = 0;
	return WIFEXITED(st) ? WEXITSTATUS(st) : 100 + WTERMSIG(st);
}

/* halat file se ek number: "key N" */
static long long stv(const char *key)
{
	FILE *f = fopen(ST, "r"); if (!f) return -1;
	char l[256]; long long v = -1; size_t k = strlen(key);
	while (fgets(l, sizeof l, f)) if (!strncmp(l, key, k) && l[k] == ' ') { v = atoll(l + k + 1); break; }
	fclose(f); return v;
}
static int stline(const char *key, char *out, size_t cap)
{
	FILE *f = fopen(ST, "r"); if (!f) return -1;
	char l[256]; int r = -1; size_t k = strlen(key);
	while (fgets(l, sizeof l, f)) if (!strncmp(l, key, k) && l[k] == ' ') { snprintf(out, cap, "%s", l + k + 1); out[strcspn(out, "\n")] = 0; r = 0; break; }
	fclose(f); return r;
}

/* monitor /audio/out se ms tak padho */
static int capture(int ms, struct cap *c)
{
	memset(c, 0, sizeof *c);
	struct zl_ring_client *cl; struct zl_ring_reader *rd; struct zl_stream_info in; char why[160];
	if (zl_ring_client_connect(OUT, "zl-audio-test", 1000, &cl)) return -1;
	struct zl_open_opts o = { 0 };
	o.cap_token_fd = -1;
	int e = zl_ring_client_open(cl, "/audio/out", &o, &rd, &in, why, sizeof why);
	if (e) { zl_ring_client_destroy(cl); return e; }
	uint64_t end = zl_now_ns() + (uint64_t)ms * 1000000ull, last_ts = 0; int prev = 0, have_prev = 0;
	while (zl_now_ns() < end) {
		struct zl_sample_hdr h; struct zl_hw_pcm p;
		int l = zl_ring_pop(rd, &h, &p, sizeof p);
		if (l == -EAGAIN) { zl_ring_wait(rd, zl_now_ns() + 50000000ull); continue; }
		if (l != (int)sizeof p) break;
		c->n++;
		if (h.flags & F_SILENCE) { c->silence++; have_prev = 0; last_ts = 0; continue; }
		if (!c->real) c->first_real_ns = zl_now_ns();
		c->real++;
		if (h.flags & ZL_F_DISCONT) c->disc++;
		else if (last_ts && h.ts_ns - last_ts != 1000000ull) c->ts_bad++;      /* mic blocks 1 ms ke: drop/dup pakdo */
		last_ts = h.ts_ns;
		for (int k = 0; k < ZL_HW_PCM_FRAMES; k++) {
			int v = p.s[k];
			if (abs(v) > c->peak) c->peak = abs(v);
			if (v >= 32767 || v <= -32768) c->clip++;
			if (have_prev && (prev < 0) != (v < 0)) c->cross++;
			prev = v; have_prev = 1;
		}
	}
	zl_ring_client_close_stream(cl, in.stream_id, rd);
	zl_ring_client_destroy(cl);
	return 0;
}

static int t_run(void)
{
	msleep(1500);
	char mic[160]; stline("mic", mic, sizeof mic);
	long long played = stv("played"), xr = stv("xruns"), late = stv("late_ticks");
	printf("    1.5 s baad: mic \"%s\", played %lld, xruns %lld, late ticks %lld\n", mic, played, xr, late);
	CHECK(!strncmp(mic, "chalu", 5), "mic chalu nahi\n");
	CHECK(played > 800 && (emu || xr <= 3), "played/xruns\n");
	return 0;
}

static int t_latency(void)
{
	char l[160]; stline("latency_us", l, sizeof l);
	unsigned p50 = 0, p99 = 0, p999 = 0; unsigned long long mx = 0;
	sscanf(l, "p50 %u p99 %u p999 %u max %llu", &p50, &p99, &p999, &mx);
	printf("    mic sample ke pal se speaker tak: p50 %u us, p99 %u us, p99.9 %u us, max %llu us\n", p50, p99, p999, mx);
	unsigned w50 = 0, w99 = 0, w999 = 0; unsigned long long wmx = 0; stline("wake_us", l, sizeof l);
	sscanf(l, "p50 %u p99 %u p999 %u max %llu", &w50, &w99, &w999, &wmx);
	printf("    speaker thread tick se kitna der jaaga: p50 %u us, p99 %u us, p99.9 %u us, max %llu us\n", w50, w99, w999, wmx);
	int pf = atoi(prefill_arg);
	CHECK(p50 >= 1000 && (emu || p50 < (unsigned)(pf + 2) * 1000), "p50 (prefill + 2 ms se kam chahiye)\n");
	return 0;
}

static int t_integrity(void)
{
	struct cap c; CHECK(capture(500, &c) == 0, "monitor\n");
	double hz = c.cross / 2.0 / (c.real * 0.001);
	printf("    500 ms monitor: %d blocks (%d asli, %d chup), ts mein drop/dup %d, peak %d (8192 x -6 dB = 4106), tone %.0f Hz\n",
	       c.n, c.real, c.silence, c.ts_bad, c.peak, hz);
	CHECK(c.real > 400 && (emu || c.ts_bad == 0), "blocks\n");
	CHECK(c.peak >= 4100 && c.peak <= 4110, "gain\n");
	CHECK(hz > 990 && hz < 1010, "tone\n");
	return 0;
}

static int t_limiter(void)
{
	stop(&aud, SIGTERM);
	aud = start_aud("12", APP);
	msleep(800);
	struct cap c; CHECK(capture(400, &c) == 0, "monitor\n");
	long long lim = stv("limited");
	printf("    +12 dB (8192 -> 32690 hota): peak %d (limit 0.9 = 29490), clip %d, limiter blocks %lld\n", c.peak, c.clip, lim);
	CHECK(c.peak <= 29490 && c.peak > 29000 && c.clip == 0 && lim > 0, "limiter\n");
	return 0;
}

static int t_hwd_crash(void)
{
	long long x0 = stv("xruns");
	kill(hwd, SIGKILL); waitpid(hwd, NULL, 0); hwd = 0;
	msleep(500);
	long long x1 = stv("xruns"), sil0 = stv("silence");
	CHECK(kill(aud, 0) == 0, "zl-audiod mar gaya\n");
	uint64_t t0 = zl_now_ns();
	unlink(HW);
	hwd = start_hwd();
	struct cap c; capture(1500, &c);
	uint64_t ms = c.first_real_ns ? (c.first_real_ns - t0) / 1000000 : 0;
	msleep(600);
	long long rc = stv("mic_reconnects"), sil1 = stv("silence");
	char mic[160]; stline("mic", mic, sizeof mic);
	printf("    zl-hwd kill -9: xruns %lld -> %lld, zl-audiod zinda (chup bajaya); naya zl-hwd ke %" PRIu64 " ms baad awaaz wapas, DISCONT %d, mic reconnects %lld, mic \"%s\"\n",
	       x0, x1, ms, c.disc, rc, mic);
	CHECK(x1 > x0 && sil1 >= sil0, "xrun nahi gina\n");
	CHECK(c.first_real_ns && ms < 1500 && !strncmp(mic, "chalu", 5), "awaaz wapas nahi aayi\n");
	CHECK(c.disc >= 1 || rc >= 1, "reconnect ka nishaan nahi\n");
	return 0;
}

static int t_no_token(void)
{
	stop(&aud, SIGTERM);
	aud = start_aud("0", "/tmp/zl-at-koi-capd-nahi.sock");
	msleep(700);
	char mic[160]; stline("mic", mic, sizeof mic);
	long long played = stv("played"), xr = stv("xruns"), sil = stv("silence");
	printf("    zl-capd nahi: mic \"%s\", played %lld, xruns %lld, chup %lld\n", mic, played, xr, sil);
	CHECK(!strncmp(mic, "ijazat_nahi", 11) && played == 0 && xr == 0 && sil > 300, "bina token\n");
	return 0;
}

static int t_term(void)
{
	uint64_t t0 = zl_now_ns();
	int ex = stop(&aud, SIGTERM);
	uint64_t ms = (zl_now_ns() - t0) / 1000000;
	printf("    SIGTERM ke %" PRIu64 " ms baad band, exit %d, socket %s\n", ms, ex, access(OUT, F_OK) ? "hata" : "bacha");
	CHECK(ex == 0 && ms < 3000 && access(OUT, F_OK), "term\n");
	return 0;
}

int main(int argc, char **argv)
{
	setvbuf(stdout, NULL, _IOLBF, 0);
	signal(SIGPIPE, SIG_IGN);
	if (argc >= 3) { snprintf(cpu_arg, sizeof cpu_arg, "%s", argv[1]); snprintf(fifo_arg, sizeof fifo_arg, "%s", argv[2]); }
	if (argc >= 4) snprintf(prefill_arg, sizeof prefill_arg, "%s", argv[3]);
	if (argc >= 5) mic_cpu = atoi(argv[4]);
	if (argc >= 6 && !strcmp(argv[5], "emu")) emu = 1;
	if (emu) printf("    emulator mode: latency, xrun aur drop sirf naape jaayenge (TCG ki ghadi asli nahi)\n");
	FILE *f = fopen(MAP, "w");
	fputs("[node.\"/hw/mic/0\"]\nsignal = \"tone\"\nformat = \"pcm_s16_48k\"\nunit = \"pcm\"\nrate_hz_max = 1000\nsensitive = true\n", f);
	if (mic_cpu >= 0) fprintf(f, "cpu = %d\nfifo = %d\n", mic_cpu, atoi(fifo_arg));   /* mic producer bhi RT CPU pe */
	fclose(f);
	f = fopen(CONF, "w"); fprintf(f, "grant uid=%u node=/hw/mic/0\nverifier uid=%u\n", getuid(), getuid()); fclose(f);
	unlink(HW); unlink(APP); unlink(VER); unlink(OUT); unlink(PLAY);
	if (!(capd = fork())) {
		char *av[] = { "zl-capd", "--config", (char *)CONF, "--app-sock", (char *)APP, "--verify-sock", (char *)VER, "--status", "/tmp/zl-at.caps", NULL };
		_exit(zl_capd_main(9, av));
	}
	for (int i = 0; i < 200 && access(VER, F_OK); i++) msleep(10);
	hwd = start_hwd();
	aud = start_aud("-6", APP);
	printf("    speaker + mic thread: CPU %s, FIFO %s; zl-hwd mic producer: CPU %d; prefill %s periods (1 ms)\n", cpu_arg, fifo_arg, mic_cpu, prefill_arg);
	result("1 mic -> speaker chalu, xruns nahi", t_run());
	result("2 latency: mic ke pal se speaker tak", t_latency());
	result("3 monitor: koi block drop/dup nahi, -6 dB gain, 1 kHz", t_integrity());
	result("4 limiter: +12 dB pe bhi clip nahi", t_limiter());
	result("5 zl-hwd kill -9: chup bajta hai, wapas aane pe awaaz", t_hwd_crash());
	result("6 bina token: mic nahi, chup, crash nahi", t_no_token());
	result("7 app akeli (mic band): poori awaaz, underrun nahi", t_app_only());
	result("8 app ka volume: -6, -20 dB, mute, doosre connection se id pe", t_app_volume());
	result("9 mic + app: dono mile, mic ka ts bacha", t_app_mix());
	result("10 do zor ki apps: limiter, clip nahi", t_apps_limiter());
	result("11 app kill -9: zl-audiod zinda, slot saaf, nayi app jud sake", t_app_kill());
	result("12 8 apps tak, nauvi ko mana", t_app_full());
	result("13 galat ring / bina fds: mana, crash nahi", t_bad_ring());
	result("14 contract: zl-admitd se GRANT, speaker thread grant ke CPU pe; band = contract khatam", t_admit_grant());
	result("15 zl-admitd DENY: --cpu/--fifo pe chalta hai", t_admit_deny());
	result("16 zl-admitd nahi: --cpu/--fifo pe chalta hai", t_admit_none());
	result("17 stereo: L/R alag, mono app aur mic dono taraf barabar", t_stereo());
	result("18 SIGTERM pe saaf band", t_term());
	stop(&aud, SIGKILL); stop(&hwd, SIGTERM); stop(&capd, SIGTERM);
	unlink(MAP); unlink(CONF); unlink(ADMST); unlink(ST); unlink("/tmp/zl-at.caps");
	printf("%s: %d fail\n", fails ? "FAIL" : "PASS", fails);
	return fails;
}
