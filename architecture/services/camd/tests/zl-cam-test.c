/* zl-cam-test: zl-camd ko asli V4L2 camera pe jaanchna (QEMU: vivid, phone: CAMSS).
 * Root chahiye (uid badalne ke liye) aur /dev/video* pe capture camera. */
#define _GNU_SOURCE
#include "zl_cam.h"
#include "zl_cap.h"
#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/wait.h>

#define SOCK "/tmp/zl-cam-test.sock"
#define ST   "/tmp/zl-cam-test.status"
#define CAPP "/tmp/zl-cam-test-cap.sock"
#define CAPV "/tmp/zl-cam-test-capv.sock"
#define CAPC "/tmp/zl-cam-test-caps.conf"
static int fails, num;
static pid_t camd, capd;
static char *camd_bin, *capd_bin;

static uint64_t now_ns(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1000000000ull + t.tv_nsec; }
static void msleep(int ms) { struct timespec t = { ms / 1000, (ms % 1000) * 1000000L }; nanosleep(&t, NULL); }
static void result(const char *name, int ok) { num++; printf("%s %d %s\n", ok ? "PASS" : "FAIL", num, name); if (!ok) { fails++; printf("    FAIL\n"); } fflush(stdout); }
static int status_has(const char *s)
{
	char b[2048] = {0}; FILE *f = fopen(ST, "r"); if (!f) return 0;
	size_t n = fread(b, 1, sizeof b - 1, f); b[n] = 0; fclose(f);
	return strstr(b, s) != NULL;
}
static int wait_status(const char *s, int ms) { for (int i = 0; i < ms / 20; i++) { if (status_has(s)) return 1; msleep(20); } return status_has(s); }
static void show_status(void) { char l[256]; FILE *f = fopen(ST, "r"); if (!f) return; while (fgets(l, sizeof l, f)) printf("      | %s", l); fclose(f); }
static uint64_t sum(const uint8_t *p, size_t n) { uint64_t s = 1469598103934665603ull; for (size_t i = 0; i < n; i += 7) s = (s ^ p[i]) * 1099511628211ull; return s; }

static void start_camd(void)
{
	unlink(ST);
	camd = fork();
	if (!camd) {
		execl(camd_bin, "zl-camd", "--sock", SOCK, "--status", ST, "--allow-uids", "1000", "--size", "640x360",
		      "--cap-verify-sock", CAPV, (char *)NULL);
		_exit(127);
	}
	for (int i = 0; i < 300 && access(SOCK, F_OK); i++) msleep(10);
	wait_status("state off", 2000);
}

static int open_cam(struct zl_cam **c) { return zl_cam_open(SOCK, c); }

/* child: uid badal ke kholo; exit code = -errno ya 0 (aur PROT_WRITE mana = 0, mila = 9).
 * with_token: pehle zl-capd se token; revoke_wait: frames lete raho jab tak ijazat na jaaye (exit = 0 agar EKEYREVOKED mila) */
static int child_open_as(uid_t uid, int try_write, int with_token, int revoke_wait, pid_t *bg)
{
	pid_t p = fork();
	if (!p) {
		if (setgid(uid) || setuid(uid)) _exit(99);
		int tok = -1; char why[128];
		if (with_token && zl_cap_request(CAPP, ZL_CAM_NODE, ZL_CAP_READ | ZL_CAP_STREAM, uid == 5557 ? 5 : 30, &tok, NULL, why, sizeof why)) _exit(97);
		struct zl_cam *c; int e = zl_cam_open_token(SOCK, tok, &c, why, sizeof why);
		if (e) _exit(-e);
		if (revoke_wait) {
			struct zl_cam_frame f; int r;
			while ((r = zl_cam_next(c, &f, 5000)) == 1) zl_cam_release(c, &f);
			_exit(r == -EKEYREVOKED ? 0 : 96);
		}
		if (try_write) {
			void *w = mmap(NULL, zl_cam_info(c)->size, PROT_READ | PROT_WRITE, MAP_SHARED, zl_cam_buf_fd(c, 0), 0);
			_exit(w == MAP_FAILED ? 0 : 9);
		}
		_exit(0);
	}
	if (bg) { *bg = p; return 0; }
	int st; waitpid(p, &st, 0);
	return WIFEXITED(st) ? WEXITSTATUS(st) : 98;
}

int main(int argc, char **argv)
{
	camd_bin = argc > 1 ? argv[1] : "zl-camd";
	capd_bin = argc > 2 ? argv[2] : "zl-capd";
	setvbuf(stdout, NULL, _IOLBF, 0);
	FILE *cf = fopen(CAPC, "w");
	fprintf(cf, "grant uid=5556 node=" ZL_CAM_NODE " verbs=read,stream max_rate=60\ngrant uid=5557 node=" ZL_CAM_NODE " verbs=read,stream max_rate=5\nverifier uid=0\n");
	fclose(cf);
	unlink(CAPP); unlink(CAPV);
	if (!(capd = fork())) { execl(capd_bin, "zl-capd", "--config", CAPC, "--app-sock", CAPP, "--verify-sock", CAPV, "--status", "/tmp/zl-cam-test.caps", (char *)NULL); _exit(127); }
	for (int i = 0; i < 300 && (access(CAPP, F_OK) || access(CAPV, F_OK)); i++) msleep(10);
	start_camd();

	/* 1 */
	int ok = status_has("state off clients 0") && status_has("format 640x360 YUYV") && status_has("buffers 8");
	show_status();
	result("shuru: camera mila, koi app nahi to streaming band", ok);

	/* 2 ek app */
	struct zl_cam *a; ok = !open_cam(&a);
	int64_t lat[60], drv[60]; uint64_t last = 0, t0 = now_ns(); int got = 0, mono = 1, pattern = 0;
	if (ok) {
		const struct zl_cam_hello *h = zl_cam_info(a);
		printf("    app ko mila: %ux%u %.4s stride %u size %u, %u dmabuf fds, \"%s\" %u/%u fps\n", h->width, h->height,
		       (char *)&h->fourcc, h->stride, h->size, h->nbuf, h->card, h->fps_num, h->fps_den);
		struct zl_cam_frame f;
		while (got < 60 && zl_cam_next(a, &f, 3000) == 1) {
			uint64_t t = now_ns(); lat[got] = t - f.dq_ns; drv[got] = (int64_t)(t - f.ts_ns);
			if (got && f.seq <= last) mono = 0;
			last = f.seq;
			if (got == 30) { int d = 0; for (uint32_t i = 1; i < f.bytes; i += 997) d += f.data[i] != f.data[0]; pattern = d > 10; }
			zl_cam_release(a, &f); got++;
		}
	}
	double secs = (now_ns() - t0) / 1e9;
	for (int i = 1; i < got; i++) for (int j = i; j > 0 && lat[j] < lat[j - 1]; j--) { int64_t t = lat[j]; lat[j] = lat[j - 1]; lat[j - 1] = t; }
	for (int i = 1; i < got; i++) for (int j = i; j > 0 && drv[j] < drv[j - 1]; j--) { int64_t t = drv[j]; drv[j] = drv[j - 1]; drv[j - 1] = t; }
	printf("    %d frames %.1f fps, seq badhta %s, tasveer mein pattern %s\n", got, got / secs, mono ? "haan" : "NAHI", pattern ? "haan" : "NAHI");
	if (got) printf("    zl-camd ne driver se liya -> app ke haath: p50 %.0f us max %.0f us; driver ke timestamp se: p50 %.1f ms (vivid ka timestamp nakli/nominal hai)\n",
	                lat[got / 2] / 1e3, lat[got - 1] / 1e3, drv[got / 2] / 1e6);
	ok = ok && got == 60 && mono && pattern && wait_status("state on clients 1", 1000);
	result("ek app: frames aate, seq badhta, data asli", ok);

	/* 3 do apps, ek hi buffer (bina copy) */
	struct zl_cam *b; ok = !open_cam(&b);
	int same = 0, cmp = 0;
	if (ok) {
		struct zl_cam_frame fa, fb;
		for (int i = 0; i < 20 && cmp < 10; i++) {
			if (zl_cam_next(b, &fb, 3000) != 1) break;
			while (zl_cam_next(a, &fa, 3000) == 1 && fa.seq < fb.seq) zl_cam_release(a, &fa);
			if (fa.seq == fb.seq) { cmp++; same += fa.index == fb.index && sum(fa.data, fa.bytes) == sum(fb.data, fb.bytes); }
			zl_cam_release(a, &fa); zl_cam_release(b, &fb);
		}
	}
	printf("    %d jode frames mein se %d: dono apps ko wahi buffer aur wahi data\n", cmp, same);
	result("do apps: ek hi dmabuf, koi copy nahi", ok && cmp >= 8 && same == cmp);
	zl_cam_close(b);

	/* 4 dheema app camera ko nahi rokta */
	struct zl_cam *s; ok = !open_cam(&s);
	struct zl_cam_frame held[2]; int nh = 0;
	while (ok && nh < 2 && zl_cam_next(s, &held[nh], 3000) == 1) nh++;
	got = 0; t0 = now_ns();
	struct zl_cam_frame f;
	while (ok && got < 40 && zl_cam_next(a, &f, 3000) == 1) { zl_cam_release(a, &f); got++; }
	msleep(300);
	printf("    dheema app 2 frames pakad ke baitha; tez app ko %d frames %.1f fps mein mile\n", got, got / ((now_ns() - t0) / 1e9));
	ok = ok && nh == 2 && got == 40 && wait_status("held 2", 500);
	show_status();
	result("dheema app (frames nahi chhodta): baaki apps ko frames milte rahe", ok);
	zl_cam_close(s);
	ok = wait_status("state on clients 1", 1000);

	/* 5 app crash */
	pid_t cp = fork();
	if (!cp) { struct zl_cam *x; if (open_cam(&x)) _exit(1); struct zl_cam_frame y; zl_cam_next(x, &y, 3000); zl_cam_next(x, &y, 3000); pause(); _exit(0); }
	ok = ok && wait_status("state on clients 2", 2000) && wait_status("held 2", 2000);
	kill(cp, SIGKILL); waitpid(cp, NULL, 0);
	ok = ok && wait_status("state on clients 1", 1000);
	got = 0; while (ok && got < 20 && zl_cam_next(a, &f, 3000) == 1) { zl_cam_release(a, &f); got++; }
	zl_cam_close(a);
	int off = wait_status("state off clients 0", 1000);
	printf("    crash ke baad frames chalte rahe (%d), aakhri app gaya to camera band: %s\n", got, off ? "haan" : "NAHI");
	result("app crash: uske buffers wapas; aakhri app gaya = camera band", ok && got == 20 && off);

	/* 6 ijazat */
	int r_bad = child_open_as(5555, 0, 0, 0, NULL), r_good = child_open_as(1000, 1, 0, 0, NULL);
	struct zl_cam *m[4]; int opened = 0, busy = 0;
	for (int i = 0; i < 4; i++) { int e = open_cam(&m[i]); if (!e) opened++; else if (e == -EBUSY) busy = 1; }
	for (int i = 0; i < opened; i++) zl_cam_close(m[i]);
	printf("    uid 5555: %s, uid 1000: %s aur buffer pe likhna %s; ek saath %d apps, 4th: %s\n",
	       r_bad == EACCES ? "mana" : "GALAT", r_good == 0 ? "khula" : r_good == 9 ? "khula, PAR LIKH SAKA" : "GALAT",
	       r_good == 0 ? "mana" : "?", opened, busy ? "mana (busy)" : "GALAT");
	result("ijazat: anjaan uid mana, buffer sirf padhne ke liye, max 3 apps", r_bad == EACCES && r_good == 0 && opened == 3 && busy);
	wait_status("state off clients 0", 1000);

	/* 7 zl-capd token: bina token mana, token se khula, rate zyada mana, revoke = turant band */
	wait_status("zl-capd juda", 2000);
	int t_none = child_open_as(5556, 0, 0, 0, NULL), t_rate = child_open_as(5557, 0, 1, 0, NULL);
	pid_t tp; child_open_as(5556, 0, 1, 1, &tp);
	ok = wait_status("state on clients 1", 3000) && status_has("client uid 5556");
	uint64_t r0 = now_ns(); int nrev = 0;
	zl_cap_revoke(CAPV, 5556, ZL_CAM_NODE, &nrev);
	int st; waitpid(tp, &st, 0);
	double rev_ms = (now_ns() - r0) / 1e6;
	int t_rev = WIFEXITED(st) ? WEXITSTATUS(st) : 98;
	int off2 = wait_status("state off clients 0", 1000) && status_has("revoked 1");
	printf("    uid 5556 bina token: %s; uid 5557 (ijazat 5 Hz, camera 30): %s; token se khula: %s; revoke ke %.1f ms mein app ko pata chala: %s, camera band: %s\n",
	       t_none == EACCES ? "mana" : "GALAT", t_rate == ERANGE ? "mana (rate)" : "GALAT", ok ? "haan" : "NAHI", rev_ms,
	       t_rev == 0 ? "haan" : "NAHI", off2 ? "haan" : "NAHI");
	result("zl-capd token: bina token mana, token se khula, ijazat wapas = turant band", t_none == EACCES && t_rate == ERANGE && ok && t_rev == 0 && off2);

	/* 8 baar baar band/chalu */
	int cycles = 0;
	for (int i = 0; i < 5; i++) {
		struct zl_cam *x; if (open_cam(&x)) break;
		int g = 0; while (g < 3 && zl_cam_next(x, &f, 3000) == 1) { zl_cam_release(x, &f); g++; }
		zl_cam_close(x);
		char want[32]; snprintf(want, sizeof want, "starts %d ", 5 + i);
		if (g == 3 && wait_status("state off", 1000) && wait_status(want, 1000)) cycles++;
	}
	result("5 baar camera chalu/band: har baar frames aaye", cycles == 5);

	/* 9 SIGTERM */
	struct zl_cam *x; open_cam(&x); zl_cam_next(x, &f, 3000);
	kill(camd, SIGTERM);
	waitpid(camd, &st, 0);
	int r, left = 0;                                    /* pehle bheje frames padh lo, phir band ka pata */
	while ((r = zl_cam_next(x, &f, 1000)) == 1 && left < 10) left++;
	zl_cam_close(x);
	ok = WIFEXITED(st) && WEXITSTATUS(st) == 0 && access(SOCK, F_OK) && status_has("state off") && r == -ECONNRESET;
	result("SIGTERM: saaf band, app ko pata chala, socket hata", ok);

	kill(capd, SIGTERM); waitpid(capd, NULL, 0);
	printf("%s: %d fail\n", fails ? "FAIL" : "PASS", fails);
	return fails != 0;
}
