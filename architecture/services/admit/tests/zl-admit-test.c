/* zl-admit-test: zl-admitd (Layer 8) ka test. zl-admitd alag process, test client.
 *   zl-admit-test                  -> hisaab ke tests (kernel ko chhue bina), PC pe
 *   zl-admit-test apply CPUS       -> + kernel pe lagana (cgroup zl.rtN + SCHED_DEADLINE), root partitions chahiye (QEMU)
 * Exit code = FAIL ginti.
 */
#define _GNU_SOURCE
#include "zl_admit.h"
#include <errno.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static const char *SOCK = "/tmp/zl-adt.sock", *ST = "/tmp/zl-adt.status", *MAP = "/tmp/zl-adt.toml", *TH = "/tmp/zl-adt-thermal";
static int fails, apply;
static char cpus[16] = "2-3";
static int cpu_a = 2, cpu_b = 3;
static pid_t ad;

#define CHECK(c, ...) do { if (!(c)) { printf("    FAIL: " __VA_ARGS__); printf("  (line %d)\n", __LINE__); return 1; } } while (0)
static void result(const char *name, int bad) { printf("%s %s\n", bad ? "FAIL" : "PASS", name); fails += bad; fflush(stdout); }
static void msleep(int ms) { struct timespec ts = { ms / 1000, (long)(ms % 1000) * 1000000L }; nanosleep(&ts, NULL); }

static void set_temp(int milli)
{
	mkdir(TH, 0755);
	char d[128]; snprintf(d, sizeof d, "%s/thermal_zone0", TH); mkdir(d, 0755);
	char p[160]; snprintf(p, sizeof p, "%s/temp", d);
	FILE *f = fopen(p, "w"); fprintf(f, "%d\n", milli); fclose(f);
}

static void start(const char *extra1, const char *extra2)
{
	unlink(SOCK);
	ad = fork();
	if (!ad) {
		char *av[24]; int n = 0;
		av[n++] = "zl-admitd"; av[n++] = "--rt-cpus"; av[n++] = cpus; av[n++] = "--sock"; av[n++] = (char *)SOCK;
		av[n++] = "--status"; av[n++] = (char *)ST; av[n++] = "--hwmap"; av[n++] = (char *)MAP; av[n++] = "--thermal-dir"; av[n++] = (char *)TH;
		if (apply) av[n++] = "--apply";
		char b1[64], b2[64];
		if (extra1) { snprintf(b1, sizeof b1, "%s", extra1); for (char *t = strtok(b1, " "); t; t = strtok(NULL, " ")) av[n++] = t; }
		if (extra2) { snprintf(b2, sizeof b2, "%s", extra2); for (char *t = strtok(b2, " "); t; t = strtok(NULL, " ")) av[n++] = t; }
		av[n] = NULL;
		_exit(zl_admitd_main(n, av));
	}
	for (int i = 0; i < 300 && access(SOCK, F_OK); i++) msleep(10);
}
static int stop(void) { if (!ad) return -1; kill(ad, SIGTERM); int st; waitpid(ad, &st, 0); ad = 0; return WIFEXITED(st) ? WEXITSTATUS(st) : 100 + WTERMSIG(st); }

static int req(int fd, int cls, uint32_t rt, uint32_t per, const char *stream, struct zl_admit_reply *o)
{
	struct zl_admit_req r = { .name = "test", .cls = cls, .runtime_us = rt, .period_us = per };
	if (stream) { r.streams[0] = stream; r.n_streams = 1; }
	return zl_admit_request(fd, &r, o);
}
static int raw(int fd, const char *m, char *rep, size_t cap)
{
	if (send(fd, m, strlen(m), 0) < 0) return -errno;
	ssize_t n = recv(fd, rep, cap - 1, 0); if (n <= 0) return -1; rep[n] = 0; return 0;
}

static int t_bad(void)
{
	int fd = zl_admit_connect(SOCK); CHECK(fd >= 0, "connect\n");
	const char *bad[] = { "ADMIT runtime_us=0 period_us=1000", "ADMIT runtime_us=500 deadline_us=2000 period_us=1000",
	                      "ADMIT runtime_us=10 period_us=50", "ADMIT class=turbo runtime_us=100 period_us=1000", "HACK all", "" };
	int ok = 0; char rep[ZL_ADMIT_MSG];
	for (int i = 0; i < 6; i++) {
		if (!bad[i][0]) { if (send(fd, " ", 1, 0) == 1 && recv(fd, rep, sizeof rep - 1, 0) > 0 && !strncmp(rep, "DENY why=bad", 12)) ok++; continue; }
		if (!raw(fd, bad[i], rep, sizeof rep) && !strncmp(rep, "DENY why=bad", 12)) ok++;
	}
	struct zl_admit_reply o; req(fd, 1, 100, 1000, NULL, &o);
	printf("    6 galat requests: %d ko 'why=bad' mila; uske baad sahi request: %s\n", ok, o.granted ? "GRANT" : "DENY");
	close(fd);
	CHECK(ok == 6 && o.granted, "bad\n");
	return 0;
}

static int t_budget(void)
{
	int fds[10]; struct zl_admit_reply o; int na = 0, nb = 0;
	for (int i = 0; i < 8; i++) {
		fds[i] = zl_admit_connect(SOCK);
		CHECK(req(fds[i], 1, 2000, 10000, NULL, &o) == 0 && o.granted, "contract %d: %s %s\n", i, o.why, o.reason);
		if (o.cpu == cpu_a) na++; else if (o.cpu == cpu_b) nb++;
	}
	fds[8] = zl_admit_connect(SOCK);
	req(fds[8], 1, 2000, 10000, NULL, &o);
	printf("    2000/10000 us (0.2) ke 8 contracts: CPU %d pe %d, CPU %d pe %d; 9th: %s why=%s, offer %u us har 10000 ya 2000 us har %u us\n",
	       cpu_a, na, cpu_b, nb, o.granted ? "GRANT" : "DENY", o.why, o.offer_runtime_us, o.offer_period_us);
	CHECK(na == 4 && nb == 4, "kaam barabar nahi baanta\n");
	CHECK(!o.granted && !strcmp(o.why, "cpu") && o.offer_runtime_us == 1500 && o.offer_period_us == 13334, "9th / offer\n");
	/* offer maan lo: 1500 us */
	req(fds[8], 1, 1500, 10000, NULL, &o);
	CHECK(o.granted, "offer wala nahi mila\n");
	/* ek app band: uski jagah khaali */
	close(fds[0]); msleep(50);
	fds[9] = zl_admit_connect(SOCK);
	req(fds[9], 1, 2000, 10000, NULL, &o);
	printf("    offer (1500 us) maana: GRANT; ek app band hui, nayi 0.2 wali: %s CPU %d\n", o.granted ? "GRANT" : "DENY", o.cpu);
	CHECK(o.granted, "band app ki jagah nahi mili\n");
	for (int i = 1; i < 10; i++) close(fds[i]);
	msleep(50);
	return 0;
}

static int t_soft(void)
{
	int f1 = zl_admit_connect(SOCK), f2 = zl_admit_connect(SOCK), f3 = zl_admit_connect(SOCK), f4 = zl_admit_connect(SOCK), f5 = zl_admit_connect(SOCK);
	struct zl_admit_reply o;
	/* dono CPU pe 0.3 soft x2 = 0.6 */
	for (int i = 0; i < 4; i++) { int fd = i == 0 ? f1 : i == 1 ? f2 : i == 2 ? f3 : f4; req(fd, 2, 3000, 10000, NULL, &o); CHECK(o.granted, "soft %d: %s %s\n", i, o.why, o.reason); }
	req(f5, 2, 3000, 10000, NULL, &o);
	int soft_denied = !o.granted;
	char why[16]; snprintf(why, sizeof why, "%s", o.why);
	req(f5, 1, 3000, 10000, NULL, &o);
	printf("    soft 0.3 x4 (har CPU 0.6), 5th soft 0.3: %s (%s, soft ki had 0.80); wahi firm: %s (had 0.95)\n",
	       soft_denied ? "DENY" : "GRANT", why, o.granted ? "GRANT" : "DENY");
	CHECK(soft_denied && o.granted, "soft/firm had\n");
	close(f1); close(f2); close(f3); close(f4); close(f5); msleep(50);
	return 0;
}

static int t_irq(void)
{
	stop();
	char ex[64]; snprintf(ex, sizeof ex, "--irq-cpu %d --irq-max-runtime-us 500", cpu_a);
	start(ex, NULL);
	int f[6]; struct zl_admit_reply o; int on_irq = 0;
	for (int i = 0; i < 4; i++) { f[i] = zl_admit_connect(SOCK); req(f[i], 1, 2000, 10000, NULL, &o); if (o.cpu == cpu_a) on_irq++; CHECK(o.granted, "bada %d\n", i); }
	f[4] = zl_admit_connect(SOCK); req(f[4], 1, 2000, 10000, NULL, &o);
	char why[16]; snprintf(why, sizeof why, "%s", o.why); int g5 = o.granted; char reason[160]; snprintf(reason, sizeof reason, "%s", o.reason);
	f[5] = zl_admit_connect(SOCK); req(f[5], 1, 300, 1000, NULL, &o);
	printf("    IRQ CPU %d (had 500 us): 2000 us ke 4 jobs IRQ CPU pe %d; 5th: %s \"%s\"; chhota 300/1000: CPU %d\n",
	       cpu_a, on_irq, g5 ? "GRANT" : "DENY", reason, o.cpu);
	CHECK(on_irq == 0 && !g5 && !strcmp(why, "cpu") && o.granted && o.cpu == cpu_a, "irq niyam\n");
	for (int i = 0; i < 6; i++) close(f[i]);
	stop(); start(NULL, NULL);
	return 0;
}

static int t_hw(void)
{
	int fd = zl_admit_connect(SOCK); struct zl_admit_reply o;
	req(fd, 1, 100, 1000, "/hw/gyro@1000", &o); int g1 = o.granted;
	req(fd, 1, 100, 1000, "/hw/gyro@2000", &o);
	printf("    /hw/gyro@1000: %s; @2000: %s why=%s offer %s %u Hz\n", g1 ? "GRANT" : "DENY", o.granted ? "GRANT" : "DENY", o.why, o.offer_node, o.offer_rate_hz);
	CHECK(g1 && !o.granted && !strcmp(o.why, "hw_rate") && o.offer_rate_hz == 1000 && !strcmp(o.offer_node, "/hw/gyro"), "hw rate\n");
	req(fd, 1, 100, 1000, "/hw/koi-nahi@10", &o);
	CHECK(!o.granted && !strcmp(o.why, "no_node"), "anjaan node\n");
	req(fd, 1, 100, 1000, "/hw/mic/0@1000", &o);
	printf("    /hw/koi-nahi: why=no_node; /hw/mic/0: %s token=%s\n", o.granted ? "GRANT" : "DENY", o.token);
	CHECK(o.granted && !strcmp(o.token, "/hw/mic/0"), "mic token\n");
	close(fd); msleep(50);
	return 0;
}

static int t_thermal(void)
{
	set_temp(90000);
	int fd = zl_admit_connect(SOCK); struct zl_admit_reply o;
	req(fd, 1, 100, 1000, NULL, &o); int firm = o.granted; char why[16]; snprintf(why, sizeof why, "%s", o.why);
	req(fd, 0, 100, 1000, NULL, &o); int hard = o.granted;
	set_temp(60000);
	req(fd, 1, 100, 1000, NULL, &o);
	printf("    90 C: firm %s (%s), hard %s; 60 C: firm %s\n", firm ? "GRANT" : "DENY", why, hard ? "GRANT" : "DENY", o.granted ? "GRANT" : "DENY");
	CHECK(!firm && !strcmp(why, "thermal") && hard && o.granted, "thermal\n");
	close(fd); msleep(50);
	return 0;
}

/* ---- kernel pe lagana: har contract alag process (ek process = ek RT CPU) ---- */
struct sched_attr_k { uint32_t size, policy; uint64_t flags; int32_t nice; uint32_t prio; uint64_t runtime, deadline, period; };
static int policy_of(pid_t p) { struct sched_attr_k a; return syscall(SYS_sched_getattr, p, &a, sizeof a, 0) ? -1 : (int)a.policy; }

static int wopen[16], nwopen;        /* parent ke paas khule "ruko" pipes: har naya child inhe band kare */
static pid_t app(uint32_t rt, uint32_t per, int *pipe_r, struct zl_admit_reply *o)
{
	int pr[2], pc[2]; if (pipe(pr) || pipe(pc)) return -1;
	pid_t p = fork();
	if (!p) {
		close(pr[0]); close(pc[1]);
		for (int i = 0; i < nwopen; i++) if (wopen[i] >= 0) close(wopen[i]);   /* warna pehle wale apps ko EOF nahi milta */
		int fd = zl_admit_connect(SOCK);
		struct zl_admit_req r = { .name = "app", .cls = 1, .runtime_us = rt, .period_us = per, .tid = gettid() };
		struct zl_admit_reply x; memset(&x, 0, sizeof x);
		if (fd < 0 || zl_admit_request(fd, &r, &x)) x.granted = -1;
		if (write(pr[1], &x, sizeof x) != sizeof x) _exit(1);
		char c; (void)!read(pc[0], &c, 1);     /* parent bole tab tak contract rakho */
		_exit(0);
	}
	close(pr[1]); close(pc[0]);
	if (read(pr[0], o, sizeof *o) != sizeof *o) o->granted = -1;
	close(pr[0]);
	*pipe_r = pc[1];
	if (nwopen < 16) wopen[nwopen++] = pc[1];
	return p;
}
static void app_end(pid_t p, int w)
{
	for (int i = 0; i < nwopen; i++) if (wopen[i] == w) wopen[i] = -1;
	close(w); waitpid(p, NULL, 0);
}

static int t_apply(void)
{
	stop(); start("--limit 1.0", NULL);          /* jaan bujh ke: zl-admitd ka hisaab kernel se dheela, kernel EBUSY dikhe */
	pid_t pp[12]; int ww[12]; struct zl_admit_reply o; int g = 0, kern = 0, dl = 0, cgok = 0;
	for (int i = 0; i < 10; i++) {
		pp[i] = app(2000, 10000, &ww[i], &o);
		if (o.granted == 1) {
			g++;
			if (policy_of(pp[i]) == 6) dl++;
			char p[64], l[256]; snprintf(p, sizeof p, "/proc/%d/cgroup", (int)pp[i]);
			FILE *f = fopen(p, "r"); if (f) { if (fgets(l, sizeof l, f)) { char want[32]; snprintf(want, sizeof want, "zl.rt%d", o.cpu); if (strstr(l, want)) cgok++; } fclose(f); }
		} else if (!strcmp(o.why, "kernel")) kern++;
		if (i == 9) printf("    10th ka jawab: %s why=%s \"%s\"\n", o.granted == 1 ? "GRANT" : "DENY", o.why, o.reason);
	}
	printf("    --apply, had 1.0 (kernel 0.95): 0.2 ke 10 apps: GRANT %d (SCHED_DEADLINE %d, sahi cgroup %d), kernel ne mana kiya %d\n", g, dl, cgok, kern);
	CHECK(g == 8 && dl == 8 && cgok == 8 && kern == 2, "apply\n");
	/* ek app khatam: kernel aur zl-admitd dono ka hisaab khaali */
	app_end(pp[0], ww[0]); msleep(100);
	pp[10] = app(2000, 10000, &ww[10], &o);
	printf("    ek app khatam, nayi app: %s CPU %d applied %d\n", o.granted == 1 ? "GRANT" : "DENY", o.cpu, o.applied);
	CHECK(o.granted == 1 && o.applied == 1, "jagah wapas\n");
	/* socket band par process zinda: thread wapas SCHED_OTHER */
	for (int i = 1; i < 11; i++) app_end(pp[i], ww[i]);
	stop(); start(NULL, NULL);
	return 0;
}

static int t_reneg(void)
{
	stop(); start("--rt-cpus 2", NULL);               /* ek hi RT CPU: soft ko kam karna hi padega */
	int f1 = zl_admit_connect(SOCK), f2 = zl_admit_connect(SOCK), f3 = zl_admit_connect(SOCK), f4 = zl_admit_connect(SOCK);
	struct zl_admit_reply o; struct zl_admit_reneg ev;
	struct zl_admit_req music = { .name = "music", .cls = ZL_CLASS_SOFT, .runtime_us = 6000, .period_us = 10000, .min_runtime_us = 3000 };
	struct zl_admit_req fixed = { .name = "fixed", .cls = ZL_CLASS_SOFT, .runtime_us = 1000, .period_us = 10000 };
	CHECK(zl_admit_request(f1, &music, &o) == 0 && o.granted, "music\n");
	CHECK(zl_admit_request(f4, &fixed, &o) == 0 && o.granted, "fixed\n");
	/* hard 0.4: 0.6 + 0.1 + 0.4 = 1.1 > 0.95: music ko 0.15 chhodna hoga (fixed ka min = runtime) */
	struct zl_admit_req call = { .name = "call", .cls = ZL_CLASS_HARD, .runtime_us = 4000, .period_us = 10000 };
	CHECK(zl_admit_request(f2, &call, &o) == 0, "call\n");
	int g2 = o.granted; double util = o.util;
	int e1 = zl_admit_event(f1, &ev, 500);
	printf("    soft music 6000 (min 3000) + soft fixed 1000 (min nahi), hard call 4000: %s util %.3f; music ko RENEG: %s %u us (maanga %u, \"%s\")\n",
	       g2 ? "GRANT" : "DENY", util, e1 == 1 ? "haan" : "nahi", ev.runtime_us, ev.want_us, ev.reason);
	CHECK(g2 && e1 == 1 && ev.runtime_us == 4500 && ev.want_us == 6000 && util <= 0.95 + 1e-6, "renegotiation\n");
	int fe = zl_admit_event(f4, &ev, 100);
	CHECK(fe == 0, "fixed (min nahi) ko kam nahi karna tha\n");
	/* ek aur hard 0.3: music sirf 0.15 aur chhod sakta hai (min 3000) = jagah nahi */
	struct zl_admit_req call2 = { .name = "call2", .cls = ZL_CLASS_HARD, .runtime_us = 3000, .period_us = 10000 };
	zl_admit_request(f3, &call2, &o);
	int e3 = zl_admit_event(f1, &ev, 100);
	printf("    doosra hard 3000: %s why=%s (music min tak bhi kam ho to jagah nahi), music ko RENEG %s\n", o.granted ? "GRANT" : "DENY", o.why, e3 == 1 ? "aaya (galat)" : "nahi");
	CHECK(!o.granted && !strcmp(o.why, "cpu") && e3 == 0, "doosra hard\n");
	/* soft ko soft ke liye kam nahi karte */
	struct zl_admit_req s2 = { .name = "s2", .cls = ZL_CLASS_SOFT, .runtime_us = 500, .period_us = 10000 };
	zl_admit_request(f3, &s2, &o);
	CHECK(!o.granted && zl_admit_event(f1, &ev, 100) == 0, "soft ne soft ko kam kiya\n");
	char b[ZL_ADMIT_MSG]; zl_admit_list(f3, b, sizeof b);
	char *ml = strstr(b, "music"); char line[128] = ""; if (ml) sscanf(ml, "%127[^\n]", line);
	/* call gaya: music wapas 6000 */
	close(f2); 
	int e4 = zl_admit_event(f1, &ev, 1000);
	printf("    LIST: \"contract .. %s\"; call band: music ko RENEG %s %u us (\"%s\")\n", line, e4 == 1 ? "haan" : "nahi", ev.runtime_us, ev.reason);
	CHECK(strstr(line, "4500/10000") && strstr(line, "maanga 6000") && e4 == 1 && ev.runtime_us == 6000, "wapas badhna\n");
	close(f1); close(f3); close(f4); msleep(50);
	stop(); start(NULL, NULL);
	return 0;
}

static int t_thermal_reneg(void)
{
	set_temp(40000);
	int f1 = zl_admit_connect(SOCK), f2 = zl_admit_connect(SOCK);
	struct zl_admit_reply o; struct zl_admit_reneg ev;
	struct zl_admit_req music = { .name = "music", .cls = ZL_CLASS_SOFT, .runtime_us = 6000, .period_us = 10000, .min_runtime_us = 2000 };
	struct zl_admit_req call = { .name = "call", .cls = ZL_CLASS_HARD, .runtime_us = 3000, .period_us = 10000 };
	CHECK(zl_admit_request(f1, &music, &o) == 0 && o.granted, "music\n");
	CHECK(zl_admit_request(f2, &call, &o) == 0 && o.granted, "call\n");
	set_temp(90000);
	int e1 = zl_admit_event(f1, &ev, 1500); struct zl_admit_reneg hot = ev;
	int e2 = zl_admit_event(f2, &ev, 300);           /* hard ko kuch nahi */
	set_temp(82000);                                  /* 85 - 5 = 80 se upar: abhi bhi garam */
	int e3 = zl_admit_event(f1, &ev, 1200);
	set_temp(60000);
	int e4 = zl_admit_event(f1, &ev, 1500);
	printf("    soft music 6000 (min 2000) + hard call 3000; 90 C: music RENEG %s %u us (\"%s\"), call ko %s; 82 C (hysteresis): %s; 60 C: music RENEG %u us (\"%s\")\n",
	       e1 == 1 ? "haan" : "nahi", hot.runtime_us, hot.reason, e2 == 1 ? "RENEG (galat)" : "kuch nahi", e3 == 1 ? "badla (galat)" : "kuch nahi", ev.runtime_us, ev.reason);
	close(f1); close(f2); msleep(50);
	set_temp(40000);
	CHECK(e1 == 1 && hot.runtime_us == 2000 && e2 == 0 && e3 == 0 && e4 == 1 && ev.runtime_us == 6000, "thermal renegotiation\n");
	return 0;
}

static int t_term(void)
{
	int ex = stop();
	printf("    SIGTERM: exit %d, socket %s, halat file %s\n", ex, access(SOCK, F_OK) ? "hata" : "bacha", access(ST, F_OK) ? "hata" : "bacha");
	CHECK(ex == 0 && access(SOCK, F_OK) && access(ST, F_OK), "term\n");
	return 0;
}

int main(int argc, char **argv)
{
	setvbuf(stdout, NULL, _IOLBF, 0);
	signal(SIGPIPE, SIG_IGN);
	if (argc >= 3 && !strcmp(argv[1], "apply")) { apply = 1; snprintf(cpus, sizeof cpus, "%s", argv[2]); sscanf(cpus, "%d-%d", &cpu_a, &cpu_b); }
	FILE *f = fopen(MAP, "w");
	fputs("[node.\"/hw/gyro\"]\nsignal = \"sine3\"\nformat = \"vec3_f32\"\nrate_hz_max = 1000\n"
	      "[node.\"/hw/mic/0\"]\nsignal = \"tone\"\nformat = \"pcm_s16_48k\"\nrate_hz_max = 1000\nsensitive = true\n", f);
	fclose(f);
	set_temp(40000);
	start(NULL, NULL);
	printf("    RT CPUs %s, kernel pe lagana: %s\n", cpus, apply ? "haan" : "nahi (sirf hisaab)");
	result("1 galat requests saaf mana, phir sahi chalta hai", t_bad());
	result("2 CPU budget: har CPU 0.95, kaam failana, counter-offer, band app ki jagah", t_budget());
	result("3 soft ki had 0.80, firm 0.95", t_soft());
	result("4 IRQ wale CPU pe sirf chhote jobs", t_irq());
	result("5 hardware: rate ki had, anjaan node, mic ko token", t_hw());
	result("6 thermal: garam pe sirf hard", t_thermal());
	if (apply) result("7 kernel pe: cgroup zl.rtN + SCHED_DEADLINE, kernel EBUSY = DENY", t_apply());
	result("8 renegotiation: hard ke liye soft apne min tak kam, hard gaya to wapas", t_reneg());
	result("9 thermal: garam pe soft min tak, hysteresis, thanda pe wapas", t_thermal_reneg());
	result("10 SIGTERM pe saaf band", t_term());
	unlink(MAP);
	char cmd[64]; snprintf(cmd, sizeof cmd, "rm -rf %s", TH); (void)!system(cmd);
	printf("%s: %d fail\n", fails ? "FAIL" : "PASS", fails);
	return fails;
}
