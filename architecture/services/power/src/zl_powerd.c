/* zl_powerd.c: zl-powerd (dekho include/zl_power.h). Har 100 ms zl-admitd ki halat file (contracts
 * aur unke CPU) aur thermal zones padhta hai; badlaav ho to sysfs likhta hai. Sirf housekeeping pe.
 */
#define _GNU_SOURCE
#include "zl_power.h"
#include "../../../init/zl-init/zl_service.h"
#include <dirent.h>
#include <errno.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#define MAXCPU 64
#define MAXIDLE 10
struct saved { char path[200]; char val[32]; int have; };
struct cpu {
	int rt, contracts, active, applied;          /* active = abhi "RT on" (gehri neend band, freq upar) */
	int nidle; int has_qos, has_freq;
	struct saved qos, fmin, idle[MAXIDLE];
	unsigned on_count, off_count; uint64_t last_change_ms;
};
static struct {
	struct cpu c[MAXCPU]; int ncpu;
	const char *sysfs, *admit, *sock, *status, *thermal; int ctl;
	int screen; double temp, temp_max, warn_c, hyst_c; int warm; unsigned warnings, changes;
} P;
static volatile sig_atomic_t g_stop;
static void on_sig(int s) { (void)s; g_stop = 1; }
static uint64_t now_ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (uint64_t)t.tv_sec * 1000 + (uint64_t)t.tv_nsec / 1000000; }
static void zlog(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void zlog(const char *fmt, ...) { va_list ap; va_start(ap, fmt); fprintf(stderr, "zl-powerd: "); vfprintf(stderr, fmt, ap); fputc('\n', stderr); va_end(ap); }

static int rd(const char *p, char *o, size_t cap)
{
	FILE *f = fopen(p, "re"); if (!f) return -errno;
	if (!fgets(o, (int)cap, f)) { fclose(f); return -EIO; }
	fclose(f); o[strcspn(o, "\n")] = 0; return 0;
}
static int wr(const char *p, const char *v)
{
	FILE *f = fopen(p, "we"); if (!f) return -errno;
	int ok = fputs(v, f) >= 0; ok = (fclose(f) == 0) && ok;
	return ok ? 0 : -EIO;
}
static int save(struct saved *s, const char *path) { snprintf(s->path, sizeof s->path, "%s", path); s->have = !rd(path, s->val, sizeof s->val); return s->have; }

static void cpu_path(char *o, size_t cap, int n, const char *rel) { snprintf(o, cap, "%s/sys/devices/system/cpu/cpu%d/%s", P.sysfs, n, rel); }

static void probe(int n)
{
	struct cpu *c = &P.c[n]; char p[200];
	cpu_path(p, sizeof p, n, "power/pm_qos_resume_latency_us"); c->has_qos = save(&c->qos, p);
	cpu_path(p, sizeof p, n, "cpufreq/scaling_min_freq"); c->has_freq = save(&c->fmin, p);
	c->nidle = 0;
	for (int k = 1; k < MAXIDLE; k++) {                /* state0 (WFI/poll) hamesha chalu, baaki gehri */
		char q[220]; cpu_path(q, sizeof q, n, ""); size_t l = strlen(q);
		snprintf(q + l, sizeof q - l, "cpuidle/state%d/disable", k);
		if (!save(&c->idle[k], q)) break;
		c->nidle = k;
	}
}

static void apply(int n, int on)
{
	struct cpu *c = &P.c[n]; char v[32];
	if (c->has_qos) wr(c->qos.path, on ? "n/a" : c->qos.val);
	if (c->has_freq) {
		if (on) { char p[200]; cpu_path(p, sizeof p, n, "cpufreq/cpuinfo_max_freq"); if (!rd(p, v, sizeof v)) wr(c->fmin.path, v); }
		else wr(c->fmin.path, c->fmin.val);
	}
	for (int k = 1; k <= c->nidle; k++) wr(c->idle[k].path, on ? "1" : c->idle[k].val);
	if (c->active != on) { if (on) c->on_count++; else c->off_count++; c->last_change_ms = now_ms(); P.changes++; }
	c->active = on; c->applied = 1;
	zlog("cpu%d: %s", n, on ? "RT on (gehri neend band, frequency upar fix)" : "RT off (kernel apne hisaab se, battery)");
}

/* zl-admitd ki halat: "contract ID NAME CLASS cpu N ..." */
static void read_contracts(void)
{
	for (int i = 0; i < P.ncpu; i++) P.c[i].contracts = 0;
	FILE *f = fopen(P.admit, "re"); if (!f) return;
	char l[512];
	while (fgets(l, sizeof l, f)) {
		if (strncmp(l, "contract ", 9)) continue;
		char *p = strstr(l, " cpu "); if (!p) continue;
		int n = atoi(p + 5); if (n >= 0 && n < P.ncpu) P.c[n].contracts++;
	}
	fclose(f);
}
static void read_thermal(void)
{
	char d[200]; snprintf(d, sizeof d, "%s%s", P.sysfs, P.thermal);
	DIR *D = opendir(d); if (!D) { P.temp = -1000; return; }
	struct dirent *e; double mx = -1000;
	while ((e = readdir(D))) {
		if (strncmp(e->d_name, "thermal_zone", 12)) continue;
		char p[520], v[32]; snprintf(p, sizeof p, "%s/%s/temp", d, e->d_name);
		if (!rd(p, v, sizeof v)) { double t = atof(v) / 1000.0; if (t > mx) mx = t; }
	}
	closedir(D);
	P.temp = mx; if (mx > P.temp_max) P.temp_max = mx;
	if (mx <= -999) return;
	if (!P.warm && mx >= P.warn_c) { P.warm = 1; P.warnings++; zlog("garmi: %.1f C (chetavni %.0f C pe; throttling se pehle)", mx, P.warn_c); }
	else if (P.warm && mx <= P.warn_c - P.hyst_c) { P.warm = 0; zlog("garmi kam: %.1f C", mx); }
}

static int status_text(char *o, size_t cap)
{
	size_t w = (size_t)snprintf(o, cap, "screen %s changes %u\n", P.screen ? "on" : "off", P.changes);
	if (P.temp > -999) w += (size_t)snprintf(o + w, cap - w, "thermal %.1f C max %.1f warn %.0f hyst %.0f %s warnings %u\n", P.temp, P.temp_max, P.warn_c, P.hyst_c, P.warm ? "garam" : "theek", P.warnings);
	else w += (size_t)snprintf(o + w, cap - w, "thermal - (koi zone nahi)\n");
	for (int i = 0; i < P.ncpu && w < cap; i++) {
		struct cpu *c = &P.c[i]; if (!c->rt) continue;
		w += (size_t)snprintf(o + w, cap - w, "cpu %d rt 1 contracts %d state %s qos %s freq %s idle_states %d on %u off %u\n", i, c->contracts,
		                      c->active ? "on" : "off", c->has_qos ? "haan" : "nahi", c->has_freq ? "haan" : "nahi", c->nidle, c->on_count, c->off_count);
	}
	return (int)w;
}
static void write_status(void)
{
	char b[4096]; status_text(b, sizeof b); char tmp[256]; snprintf(tmp, sizeof tmp, "%s.tmp", P.status);
	FILE *f = fopen(tmp, "we"); if (!f) return; fputs(b, f); fclose(f); rename(tmp, P.status);
}
static void control(int c)
{
	char m[64], r[4096]; struct pollfd pf = { c, POLLIN, 0 };
	if (poll(&pf, 1, 200) <= 0) return;
	ssize_t l = recv(c, m, sizeof m - 1, 0); if (l <= 0) return; m[l] = 0;
	struct ucred cr; socklen_t cl = sizeof cr; int root = !getsockopt(c, SOL_SOCKET, SO_PEERCRED, &cr, &cl) && cr.uid == 0;
	if (!strcmp(m, "STATUS")) status_text(r, sizeof r);
	else if (strncmp(m, "SCREEN ", 7)) snprintf(r, sizeof r, "ERR why=bad (STATUS | SCREEN on|off)");
	else if (!root) snprintf(r, sizeof r, "ERR why=denied");
	else { P.screen = !strcmp(m + 7, "on"); snprintf(r, sizeof r, "OK"); zlog("screen %s", P.screen ? "on" : "off"); }
	send(c, r, strlen(r), MSG_NOSIGNAL);
}
int zl_power_cmd(const char *sock, const char *cmd, char *out, size_t cap)
{
	if (cap) out[0] = 0;
	int fd = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0); if (fd < 0) return -errno;
	struct sockaddr_un a = { .sun_family = AF_UNIX }; snprintf(a.sun_path, sizeof a.sun_path, "%s", sock ? sock : ZL_POWER_SOCK);
	if (connect(fd, (struct sockaddr *)&a, sizeof a) || send(fd, cmd, strlen(cmd), MSG_NOSIGNAL) < 0) { int e = -errno; close(fd); return e; }
	struct pollfd pf = { fd, POLLIN, 0 }; if (poll(&pf, 1, 2000) <= 0) { close(fd); return -ETIMEDOUT; }
	ssize_t n = recv(fd, out, cap ? cap - 1 : 0, 0); close(fd);
	if (n < 0) return -errno;
	out[n] = 0;
	return !strncmp(out, "ERR", 3) ? (strstr(out, "denied") ? -EPERM : -EINVAL) : 0;
}

/* "2-3" / "2,3" */
static void parse_cpus(const char *s)
{
	for (const char *p = s; *p; ) {
		char *e; long a = strtol(p, &e, 10), b = a; if (e == p) break;
		if (*e == '-') { p = e + 1; b = strtol(p, &e, 10); }
		for (long i = a; i <= b && i < MAXCPU; i++) if (i >= 0) P.c[i].rt = 1;
		p = *e == ',' ? e + 1 : e;
	}
}

int zl_powerd_main(int argc, char **argv)
{
	memset(&P, 0, sizeof P);
	P.sysfs = ""; P.admit = "/run/zl/admit"; P.sock = ZL_POWER_SOCK; P.status = ZL_POWER_STATUS; P.thermal = "/sys/class/thermal";
	P.screen = 1; P.warn_c = 80; P.hyst_c = 5; P.temp_max = -1000; P.ctl = -1;
	const char *rt = NULL;
	for (int i = 1; i + 1 < argc; i += 2) {
		const char *k = argv[i], *v = argv[i + 1];
		if (!strcmp(k, "--rt-cpus")) rt = v;
		else if (!strcmp(k, "--sysfs")) P.sysfs = v;
		else if (!strcmp(k, "--admit-status")) P.admit = v;
		else if (!strcmp(k, "--warn-c")) P.warn_c = atof(v);
		else if (!strcmp(k, "--hyst-c")) P.hyst_c = atof(v);
		else if (!strcmp(k, "--sock")) P.sock = v;
		else if (!strcmp(k, "--status")) P.status = v;
		else { fprintf(stderr, "zl-powerd [--rt-cpus 2-3] [--admit-status F] [--warn-c 80] [--hyst-c 5] [--sysfs ROOT] [--sock P] [--status P]\n"); return 2; }
	}
	if (argc % 2 == 0) { fprintf(stderr, "zl-powerd: option ki value nahi\n"); return 2; }
	char cl[1024] = "";
	if (!rt) {                                            /* boot line ka zl.rt=2-3 (zl-init wala) */
		FILE *f = fopen("/proc/cmdline", "re"); if (f) { if (!fgets(cl, sizeof cl, f)) cl[0] = 0; fclose(f); }
		char *p = strstr(cl, "zl.rt="); if (p) { rt = p + 6; p[6 + strcspn(p + 6, " \n")] = 0; }
	}
	if (!rt || !*rt) { zlog("koi RT CPU nahi (--rt-cpus ya zl.rt=), kuch nahi karna"); }
	else parse_cpus(rt);
	char p[200]; for (P.ncpu = 0; P.ncpu < MAXCPU; P.ncpu++) { snprintf(p, sizeof p, "%s/sys/devices/system/cpu/cpu%d", P.sysfs, P.ncpu); if (access(p, F_OK)) break; }
	for (int i = 0; i < P.ncpu; i++) if (P.c[i].rt) {
		probe(i);
		zlog("cpu%d: RT CPU; PM QoS %s, cpufreq %s, gehri idle states %d", i, P.c[i].has_qos ? "haan" : "nahi", P.c[i].has_freq ? "haan" : "nahi", P.c[i].nidle);
	}
	signal(SIGPIPE, SIG_IGN);
	struct sigaction sa = { .sa_handler = on_sig }; sigaction(SIGTERM, &sa, NULL); sigaction(SIGINT, &sa, NULL);
	struct sockaddr_un a = { .sun_family = AF_UNIX }; snprintf(a.sun_path, sizeof a.sun_path, "%s", P.sock); unlink(P.sock);
	P.ctl = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
	if (P.ctl < 0 || bind(P.ctl, (struct sockaddr *)&a, sizeof a) || listen(P.ctl, 8)) { zlog("%s: %s", P.sock, strerror(errno)); return 1; }
	chmod(P.sock, 0666);
	zl_service_ready();
	int wd = zl_service_watchdog_ms(); uint64_t next = 0;
	while (!g_stop) {
		struct pollfd pf = { P.ctl, POLLIN, 0 };
		poll(&pf, 1, 100);
		if (pf.revents & POLLIN) { int c; while ((c = accept4(P.ctl, NULL, NULL, SOCK_CLOEXEC)) >= 0) { control(c); close(c); } }
		read_contracts(); read_thermal();
		for (int i = 0; i < P.ncpu; i++) if (P.c[i].rt) {
			int want = P.c[i].contracts > 0;
			if (!P.c[i].applied || want != P.c[i].active) apply(i, want);
		}
		if (wd) zl_service_alive();
		if (now_ms() >= next) { write_status(); next = now_ms() + 500; }
	}
	for (int i = 0; i < P.ncpu; i++) if (P.c[i].rt && P.c[i].applied) {   /* purani values wapas */
		struct cpu *c = &P.c[i];
		if (c->has_qos) wr(c->qos.path, c->qos.val);
		if (c->has_freq) wr(c->fmin.path, c->fmin.val);
		for (int k = 1; k <= c->nidle; k++) wr(c->idle[k].path, c->idle[k].val);
	}
	close(P.ctl); unlink(P.sock); unlink(P.status);
	zlog("band, purani values wapas");
	return 0;
}
