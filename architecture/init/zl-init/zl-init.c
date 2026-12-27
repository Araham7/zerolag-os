// zl-init.c: ZeroLag OS ka PID 1 (pehla chhota version)
//
// Kernel ke baad sabse pehle yahi chalta hai. Kaam:
//   1. zaroori filesystems mount: /proc /sys /dev /dev/pts /dev/shm /run /tmp, debugfs, tracefs
//   2. RT CPUs ka setup: kernel cmdline mein zl.rt=LIST ho to /usr/bin/zl-rtsetup chalao
//      (zl.hk=LIST ho to --hk bhi). Fail ho to boot rukta nahi, log mein "RT setup FAIL".
//   3. main program chalao: zl.run=PATH (default /bin/sh), apne session aur /dev/console ke saath
//   4. hamesha: har khatam hue process ko saaf karo (zombie reaping, signalfd + waitpid)
//   5. main program khatam: zl.respawn=N baar dobara chalao, phir sync + power off
//   6. SIGTERM = power off, SIGINT (Ctrl-Alt-Del) = reboot, SIGUSR1 = halt
//   7. services: zl.svcdir (default /etc/zl/services) ki *.toml files padh ke, "after" ke order
//      mein chalao; har service ko uska CPU / cgroup aur scheduler budget (SCHED_DEADLINE,
//      FIFO ya normal) do. Kernel admission mana kare (EBUSY) to service "refused", chalti nahi.
//      Budget se zyada maanga (SIGXCPU) = deadline overrun ginti. restart = always / on-failure /
//      never, max_restarts tak. Halat /run/zl/services mein.
//   8. control socket /run/zl/init.sock (sirf root, 0600): zl-ctl status | start | stop | restart NAME
//
// Har kadam ka log "[  t.ttt] zl-init: ..." (boot se seconds) console pe aur /run/zl/boot.log mein.
// PID 1 kabhi exit nahi karta: exit = kernel panic. Isliye har galti sirf log hoti hai.
//
// Build (static, arm64): aarch64-linux-gnu-gcc -O2 -Wall -static zl-init.c -o zl-init
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <dirent.h>
#include <sched.h>
#include <stdint.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/syscall.h>
#include <sys/mount.h>
#include <sys/reboot.h>
#include <sys/signalfd.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define RTSETUP "/usr/bin/zl-rtsetup"

static FILE *blog;                         // /run/zl/boot.log (mount ke baad)
static char c_rt[128], c_hk[128], c_run[256] = "/bin/sh", c_svcdir[256] = "/etc/zl/services";
static int c_respawn;

static double uptime(void)
{
	struct timespec t;
	clock_gettime(CLOCK_BOOTTIME, &t);
	return t.tv_sec + t.tv_nsec / 1e9;
}

static void logf_(const char *fmt, ...)
{
	char msg[512];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(msg, sizeof(msg), fmt, ap);
	va_end(ap);
	double t = uptime();
	dprintf(2, "[%8.3f] zl-init: %s\n", t, msg);
	if (blog) { fprintf(blog, "[%8.3f] %s\n", t, msg); fflush(blog); }
}
#define LOG(...) logf_(__VA_ARGS__)

static void do_mount(const char *src, const char *dst, const char *type, unsigned long fl, const char *data)
{
	mkdir(dst, 0755);
	if (mount(src, dst, type, fl, data) && errno != EBUSY)
		LOG("mount %s (%s): %s", dst, type, strerror(errno));
}

static void mount_all(void)
{
	do_mount("proc", "/proc", "proc", MS_NOSUID | MS_NODEV | MS_NOEXEC, NULL);
	do_mount("sys", "/sys", "sysfs", MS_NOSUID | MS_NODEV | MS_NOEXEC, NULL);
	do_mount("dev", "/dev", "devtmpfs", MS_NOSUID, "mode=0755");
	do_mount("devpts", "/dev/pts", "devpts", MS_NOSUID | MS_NOEXEC, "gid=5,mode=620");
	do_mount("shm", "/dev/shm", "tmpfs", MS_NOSUID | MS_NODEV, "mode=1777");
	do_mount("run", "/run", "tmpfs", MS_NOSUID | MS_NODEV, "mode=0755");
	do_mount("tmp", "/tmp", "tmpfs", MS_NOSUID | MS_NODEV, "mode=1777");
	do_mount("none", "/sys/kernel/debug", "debugfs", 0, NULL);
	do_mount("none", "/sys/kernel/tracing", "tracefs", 0, NULL);
	mkdir("/run/zl", 0755);
	blog = fopen("/run/zl/boot.log", "ae");
	LOG("filesystems mount: /proc /sys /dev /dev/pts /dev/shm /run /tmp debugfs tracefs");
}

// kernel cmdline se zl.rt=, zl.hk=, zl.run=, zl.respawn=
static void read_cmdline(void)
{
	char buf[4096];
	int fd = open("/proc/cmdline", O_RDONLY | O_CLOEXEC);
	ssize_t n = fd < 0 ? -1 : read(fd, buf, sizeof(buf) - 1);
	if (fd >= 0) close(fd);
	if (n <= 0) { LOG("/proc/cmdline nahi padh paya"); return; }
	buf[n] = 0;
	for (char *save, *tok = strtok_r(buf, " \n", &save); tok; tok = strtok_r(NULL, " \n", &save)) {
		if (!strncmp(tok, "zl.rt=", 6)) snprintf(c_rt, sizeof(c_rt), "%s", tok + 6);
		else if (!strncmp(tok, "zl.hk=", 6)) snprintf(c_hk, sizeof(c_hk), "%s", tok + 6);
		else if (!strncmp(tok, "zl.run=", 7)) snprintf(c_run, sizeof(c_run), "%s", tok + 7);
		else if (!strncmp(tok, "zl.respawn=", 11)) c_respawn = atoi(tok + 11);
		else if (!strncmp(tok, "zl.svcdir=", 10)) snprintf(c_svcdir, sizeof(c_svcdir), "%s", tok + 10);
	}
	LOG("cmdline: zl.rt=%s zl.hk=%s zl.run=%s zl.respawn=%d", c_rt[0] ? c_rt : "-",
	    c_hk[0] ? c_hk : "-", c_run, c_respawn);
}

static sigset_t init_mask;                 // PID 1 ke signals (signalfd); bachchon mein wapas khule

static pid_t spawn(char *const argv[], int own_console)
{
	pid_t p = fork();
	if (p < 0) { LOG("fork: %s", strerror(errno)); return -1; }
	if (p == 0) {
		sigprocmask(SIG_UNBLOCK, &init_mask, NULL);
		if (own_console) {
			setsid();
			int fd = open("/dev/console", O_RDWR);
			if (fd >= 0) {
				ioctl(fd, TIOCSCTTY, 1);
				dup2(fd, 0); dup2(fd, 1); dup2(fd, 2);
				if (fd > 2) close(fd);
			}
		}
		execv(argv[0], argv);
		dprintf(2, "zl-init: exec %s: %s\n", argv[0], strerror(errno));
		_exit(127);
	}
	return p;
}

// Ek bachche ka intezaar, beech mein aaye doosre (orphan) processes bhi saaf karte hue
static int wait_for(pid_t want)
{
	for (;;) {
		int st;
		pid_t p = waitpid(-1, &st, 0);
		if (p < 0) { if (errno == EINTR) continue; return -1; }
		if (p == want) return st;
	}
}

static void rt_setup(void)
{
	if (!c_rt[0]) { LOG("zl.rt nahi diya: RT setup chhoda"); return; }
	if (access(RTSETUP, X_OK)) { LOG("RT setup FAIL: %s nahi mila", RTSETUP); return; }
	char *argv[8] = { RTSETUP, "--rt", c_rt, NULL };
	if (c_hk[0]) { argv[3] = "--hk"; argv[4] = c_hk; argv[5] = NULL; }
	double t0 = uptime();
	pid_t p = spawn(argv, 0);
	int st = p > 0 ? wait_for(p) : -1;
	int code = st >= 0 && WIFEXITED(st) ? WEXITSTATUS(st) : -1;
	LOG("RT setup %s (zl-rtsetup exit %d, %.0f ms)", code == 0 ? "ok" : "FAIL", code, (uptime() - t0) * 1000);
}

static void shutdown_now(int how, const char *why)
{
	LOG("%s: sab processes ko SIGTERM, phir SIGKILL, sync", why);
	kill(-1, SIGTERM);
	struct timespec ts = { 0, 500 * 1000 * 1000 };
	nanosleep(&ts, NULL);
	kill(-1, SIGKILL);
	while (waitpid(-1, NULL, WNOHANG) > 0)
		;
	sync();
	if (blog) fclose(blog), blog = NULL;
	reboot(how);
	for (;;) pause();                   // reboot fail hua to bhi PID 1 exit nahi karta
}

// ======================= services =======================
// Manifest (TOML ka chhota hissa: [section], key = "string" | number | true/false | ["a", "b"]):
//   name = "zl-audiod"            exec = "/usr/lib/zl/zl-audiod --rate 48000"
//   class = "rt"                  # rt | normal
//   cpu = 3                       # rt: kis RT CPU pe (cgroup zl.rt<cpu>)
//   after = ["zl-hwd"]
//   [budget] policy = "deadline"  # deadline | fifo | other
//            runtime_us = 300  deadline_us = 2000  period_us = 2000   priority = 50 (fifo)
//            overrun = "throttle"   # throttle (default): budget khatam = kernel agle period tak rokta hai
//                                 # kill: SCHED_FLAG_DL_OVERRUN, SIGXCPU = band + overrun ginti + restart
//            after_ready = true     # budget tab lagao jab service "ready" bheje (zl_service.h);
//            ready_timeout_ms = 3000   tab tak service normal scheduler pe apni taiyaari karti hai
//   [memory] lock = true             # service ready se pehle mlockall kare (ZL_MEMORY_LOCK=1), zl-init check
//            max_mb = 64             # RLIMIT_AS
//   [health] restart = "always"   # always | on-failure | never
//            max_restarts = 3
//            watchdog_ms = 500       # service har 500 ms mein zl_service_alive() bheje, warna band + restart niyam
#define MAXSVC 32
#define MAXARG 16
enum { S_WAIT, S_RUN, S_DONE, S_FAILED, S_REFUSED, S_BLOCKED, S_START, S_STOPPED };
static const char *sname[] = { "waiting", "running", "done", "failed", "refused", "blocked", "starting", "stopped" };
struct svc {
	char name[48], exec[256], class_[16], policy[16], restart[16], file[64], overrun[16];
	char after[8][48]; int nafter;
	int cpu, prio, max_restarts;
	uint64_t run_us, dl_us, per_us;
	int state, restarts, overruns, last_exit, err;
	int after_ready, ready_ms, mlock, max_mb, readyfd, vmlck_kb;
	int stopping, start_after_stop;     // zl-ctl stop / restart
	int watchdog_ms, watchdog_fd, watchdog_fired, watchdog_kills; // watchdog
	pid_t pid;
	double started, ready_deadline, watchdog_deadline;
};
static struct svc svcs[MAXSVC];
static int nsvc;

struct zl_sched_attr {
	uint32_t size, sched_policy; uint64_t sched_flags; int32_t sched_nice; uint32_t sched_priority;
	uint64_t sched_runtime, sched_deadline, sched_period; uint32_t util_min, util_max;
};
#define ZL_SCHED_DEADLINE 6
#define ZL_FLAG_DL_OVERRUN 0x04

static char *trim(char *t)
{
	while (*t == ' ' || *t == '\t') t++;
	char *e = t + strlen(t);
	while (e > t && (e[-1] == ' ' || e[-1] == '\t' || e[-1] == '\r' || e[-1] == '\n')) *--e = 0;
	return t;
}
static void unquote(char *dst, size_t n, char *v)
{
	v = trim(v);
	size_t l = strlen(v);
	if (l >= 2 && v[0] == '"' && v[l - 1] == '"') { v[l - 1] = 0; v++; }
	snprintf(dst, n, "%s", v);
}

static int load_manifest(const char *dir, const char *fname, struct svc *sv)
{
	char path[1024], line[512], sect[32] = "";
	snprintf(path, sizeof(path), "%.255s/%.63s", dir, fname);
	FILE *f = fopen(path, "re");
	if (!f) return -1;
	memset(sv, 0, sizeof(*sv));
	snprintf(sv->file, sizeof(sv->file), "%.60s", fname);
	strcpy(sv->class_, "normal"); strcpy(sv->policy, "other"); strcpy(sv->restart, "on-failure"); strcpy(sv->overrun, "throttle");
	sv->cpu = -1; sv->max_restarts = 3; sv->prio = 50; sv->ready_ms = 3000; sv->readyfd = -1; sv->watchdog_fd = -1;
	int lineno = 0, bad = 0;
	while (fgets(line, sizeof(line), f)) {
		lineno++;
		int inq = 0;                                       // '#' string ke bahar = comment
		for (char *c = line; *c; c++) {
			if (*c == '"') inq = !inq;
			else if (*c == '#' && !inq) { *c = 0; break; }
		}
		char *t = trim(line);
		if (!*t) continue;
		if (*t == '[') { char *e = strchr(t, ']'); if (e) *e = 0; snprintf(sect, sizeof(sect), "%s", t + 1); continue; }
		char *eq = strchr(t, '=');
		if (!eq) { LOG("%s:%d: '=' nahi mila, line chhodi", fname, lineno); bad++; continue; }
		*eq = 0;
		char *k = trim(t), *v = trim(eq + 1);
		if (!*sect && !strcmp(k, "name")) unquote(sv->name, sizeof(sv->name), v);
		else if (!*sect && !strcmp(k, "exec")) unquote(sv->exec, sizeof(sv->exec), v);
		else if (!*sect && !strcmp(k, "class")) unquote(sv->class_, sizeof(sv->class_), v);
		else if (!*sect && !strcmp(k, "cpu")) sv->cpu = atoi(v);
		else if (!*sect && !strcmp(k, "after")) {
			for (char *q = strchr(v, '"'); q && sv->nafter < 8; ) {
				char *e = strchr(q + 1, '"');
				if (!e) break;
				*e = 0;
				snprintf(sv->after[sv->nafter++], 48, "%s", q + 1);
				q = strchr(e + 1, '"');
			}
		}
		else if (!strcmp(sect, "budget") && !strcmp(k, "policy")) unquote(sv->policy, sizeof(sv->policy), v);
		else if (!strcmp(sect, "budget") && !strcmp(k, "runtime_us")) sv->run_us = strtoull(v, 0, 10);
		else if (!strcmp(sect, "budget") && !strcmp(k, "deadline_us")) sv->dl_us = strtoull(v, 0, 10);
		else if (!strcmp(sect, "budget") && !strcmp(k, "period_us")) sv->per_us = strtoull(v, 0, 10);
		else if (!strcmp(sect, "budget") && !strcmp(k, "priority")) sv->prio = atoi(v);
		else if (!strcmp(sect, "budget") && !strcmp(k, "overrun")) unquote(sv->overrun, sizeof(sv->overrun), v);
		else if (!strcmp(sect, "budget") && !strcmp(k, "after_ready")) sv->after_ready = !strcmp(v, "true");
		else if (!strcmp(sect, "budget") && !strcmp(k, "ready_timeout_ms")) sv->ready_ms = atoi(v);
		else if (!strcmp(sect, "memory") && !strcmp(k, "lock")) sv->mlock = !strcmp(v, "true");
		else if (!strcmp(sect, "memory") && !strcmp(k, "max_mb")) sv->max_mb = atoi(v);
		else if (!strcmp(sect, "health") && !strcmp(k, "restart")) unquote(sv->restart, sizeof(sv->restart), v);
		else if (!strcmp(sect, "health") && !strcmp(k, "max_restarts")) sv->max_restarts = atoi(v);
		else if (!strcmp(sect, "health") && !strcmp(k, "watchdog_ms")) sv->watchdog_ms = atoi(v);
	}
	fclose(f);
	if (!sv->name[0] || !sv->exec[0]) { LOG("%s: name ya exec nahi, service chhodi", fname); return -1; }
	if (!strcmp(sv->policy, "deadline") && (!sv->run_us || !sv->per_us)) { LOG("%s: deadline ke liye runtime_us aur period_us chahiye", fname); return -1; }
	if (!sv->dl_us) sv->dl_us = sv->per_us;
	if (!strcmp(sv->class_, "rt") && sv->cpu < 0) { LOG("%s: class rt ke liye cpu chahiye", fname); return -1; }
	if (bad) LOG("%s: %d galat line", fname, bad);
	return 0;
}

static void print_status(FILE *f)
{
	fprintf(f, "%-18s %-8s %6s %4s %-9s %-16s %8s %8s %5s %8s %14s\n", "SERVICE", "STATE", "PID", "CPU", "POLICY", "BUDGET(us)", "RESTARTS", "OVERRUNS", "EXIT", "MLOCK_KB", "WATCHDOG_KILLS");
	for (int i = 0; i < nsvc; i++) {
		struct svc *v = &svcs[i];
		char b[32] = "-";
		if (!strcmp(v->policy, "deadline")) snprintf(b, sizeof(b), "%llu/%llu/%llu", (unsigned long long)v->run_us, (unsigned long long)v->dl_us, (unsigned long long)v->per_us);
		else if (!strcmp(v->policy, "fifo")) snprintf(b, sizeof(b), "prio %d", v->prio);
		char cpu[16] = "-";
		if (v->cpu >= 0) snprintf(cpu, sizeof(cpu), "%d", v->cpu);
		fprintf(f, "%-18s %-8s %6d %4s %-9s %-16s %8d %8d %5d %8d %14d\n", v->name, sname[v->state],
		        (v->state == S_RUN || v->state == S_START) ? v->pid : 0, cpu, v->policy, b, v->restarts,
		        v->overruns, v->last_exit, v->vmlck_kb, v->watchdog_kills);
	}
}

static void write_status(void)
{
	FILE *f = fopen("/run/zl/services.tmp", "we");
	if (!f) return;
	print_status(f);
	fclose(f);
	rename("/run/zl/services.tmp", "/run/zl/services");
}

static struct svc *find_svc(const char *name)
{
	for (int i = 0; i < nsvc; i++) if (!strcmp(svcs[i].name, name)) return &svcs[i];
	return NULL;
}

// Scheduler budget lagao: tid 0 = khud (child), warna service ka thread (after_ready).
// 0 = ok, warna errno.
static int svc_apply_budget(struct svc *v, pid_t tid)
{
	if (!strcmp(v->policy, "deadline")) {
		struct zl_sched_attr a = { .size = sizeof(a), .sched_policy = ZL_SCHED_DEADLINE,
			.sched_flags = strcmp(v->overrun, "kill") ? 0 : ZL_FLAG_DL_OVERRUN, .sched_runtime = v->run_us * 1000,
			.sched_deadline = v->dl_us * 1000, .sched_period = v->per_us * 1000 };
		if (syscall(SYS_sched_setattr, tid, &a, 0)) return errno;
	} else if (!strcmp(v->policy, "fifo")) {
		struct sched_param sp = { .sched_priority = v->prio };
		if (sched_setscheduler(tid, SCHED_FIFO, &sp)) return errno;
	}
	return 0;
}

// Child mein: cgroup, CPU, scheduler, phir exec. Galti ka errno pipe se parent ko.
static void svc_child(struct svc *v, int errfd, int readyw, int wdw)
{
	sigprocmask(SIG_UNBLOCK, &init_mask, NULL);
	setsid();
	int e = 0;
	const char *stage = "";
	if (!strcmp(v->class_, "rt")) {
		char p[128], pid[16];
		// zl-rtsetup --threaded: cgroup "threaded" hai to cgroup.threads (exec se pehle yahi ek thread hai,
		// aur service ke naye threads isi cgroup mein paida honge)
		char ty[32] = "";
		snprintf(p, sizeof(p), "/sys/fs/cgroup/zl.rt%d/cgroup.type", v->cpu);
		int tf = open(p, O_RDONLY | O_CLOEXEC);
		if (tf >= 0) { if (read(tf, ty, sizeof(ty) - 1) < 0) ty[0] = 0; close(tf); }
		snprintf(p, sizeof(p), "/sys/fs/cgroup/zl.rt%d/%s", v->cpu, strncmp(ty, "threaded", 8) ? "cgroup.procs" : "cgroup.threads");
		snprintf(pid, sizeof(pid), "%d", getpid());
		int fd = open(p, O_WRONLY | O_CLOEXEC);
		if (fd < 0 || write(fd, pid, strlen(pid)) < 0) { e = errno; stage = "cgroup"; }
		if (fd >= 0) close(fd);
		if (!e) {
			cpu_set_t one; CPU_ZERO(&one); CPU_SET(v->cpu, &one);
			if (sched_setaffinity(0, sizeof(one), &one)) { e = errno; stage = "affinity"; }
		}
	}
	if (!e && v->max_mb > 0) {
		struct rlimit rl = { (rlim_t)v->max_mb << 20, (rlim_t)v->max_mb << 20 };
		if (setrlimit(RLIMIT_AS, &rl)) { e = errno; stage = "max_mb"; }
	}
	if (!e && v->mlock) {
		struct rlimit rl = { RLIM_INFINITY, RLIM_INFINITY };
		setrlimit(RLIMIT_MEMLOCK, &rl);
		setenv("ZL_MEMORY_LOCK", "1", 1);
	}
	if (!e && v->watchdog_ms > 0) {
		// watchdog pipe (non-blocking): service zl_service_alive() se ek byte likhti hai
		int fd = fcntl(wdw, F_DUPFD, 10);
		if (fd < 0) { e = errno; stage = "watchdog-fd"; }
		else {
			char b[16]; snprintf(b, sizeof(b), "%d", fd); setenv("ZL_WATCHDOG_FD", b, 1);
			snprintf(b, sizeof(b), "%d", v->watchdog_ms); setenv("ZL_WATCHDOG_MS", b, 1);
		}
	}
	if (!e && v->after_ready) {
		// ready pipe: CLOEXEC ke bina ek nayi fd (>= 10), service zl_service_ready() se likhegi
		int fd = fcntl(readyw, F_DUPFD, 10);
		if (fd < 0) { e = errno; stage = "ready-fd"; }
		else { char b[16]; snprintf(b, sizeof(b), "%d", fd); setenv("ZL_READY_FD", b, 1); }
	} else if (!e) {
		e = svc_apply_budget(v, 0);
		if (e) stage = "deadline";
	}
	if (!e) {
		char buf[256], *argv[MAXARG + 1];
		int n = 0;
		snprintf(buf, sizeof(buf), "%s", v->exec);
		for (char *save, *t = strtok_r(buf, " ", &save); t && n < MAXARG; t = strtok_r(NULL, " ", &save)) argv[n++] = t;
		argv[n] = NULL;
		int fd = open("/dev/console", O_RDWR);
		if (fd >= 0) { dup2(fd, 1); dup2(fd, 2); if (fd > 2) close(fd); }
		execv(argv[0], argv);
		e = errno; stage = "exec";
	}
	char msg[64];
	int l = snprintf(msg, sizeof(msg), "%d %s", e, stage);
	if (write(errfd, msg, l) < 0) {}
	_exit(111);
}

static void svc_start(struct svc *v)
{
	int pfd[2], rfd[2] = { -1, -1 }, wfd[2] = { -1, -1 };
	if (pipe2(pfd, O_CLOEXEC) || (v->after_ready && pipe2(rfd, O_CLOEXEC)) ||
	    (v->watchdog_ms > 0 && pipe2(wfd, O_CLOEXEC | O_NONBLOCK))) {
		LOG("%s: pipe: %s", v->name, strerror(errno)); v->state = S_FAILED; return;
	}
	pid_t p = fork();
	if (p == 0) { close(pfd[0]); if (rfd[0] >= 0) close(rfd[0]); if (wfd[0] >= 0) close(wfd[0]); svc_child(v, pfd[1], rfd[1], wfd[1]); }
	close(pfd[1]);
	if (rfd[1] >= 0) close(rfd[1]);
	if (wfd[1] >= 0) close(wfd[1]);
	if (p < 0) { close(pfd[0]); if (rfd[0] >= 0) close(rfd[0]); if (wfd[0] >= 0) close(wfd[0]); LOG("%s: fork: %s", v->name, strerror(errno)); v->state = S_FAILED; return; }
	char msg[64] = "";
	ssize_t n = read(pfd[0], msg, sizeof(msg) - 1);   // exec hua to EOF (CLOEXEC)
	close(pfd[0]);
	if (n > 0) {
		if (rfd[0] >= 0) close(rfd[0]);
		if (wfd[0] >= 0) close(wfd[0]);
		msg[n] = 0;
		int e = atoi(msg);
		char *stage = strchr(msg, ' ');
		stage = stage ? stage + 1 : "?";
		waitpid(p, NULL, 0);
		v->err = e;
		if (!strcmp(stage, "deadline") && e == EBUSY) {
			v->state = S_REFUSED;
			LOG("%s: kernel ne DL budget %llu/%llu us mana kiya (CPU %d bhara): service nahi chali",
			    v->name, (unsigned long long)v->run_us, (unsigned long long)v->per_us, v->cpu);
		} else {
			v->state = S_FAILED;
			LOG("%s: start fail (%s: %s)", v->name, stage, strerror(e));
		}
		return;
	}
	v->pid = p; v->started = uptime(); v->vmlck_kb = 0;
	v->watchdog_fd = wfd[0]; v->watchdog_fired = 0; v->watchdog_deadline = v->started + v->watchdog_ms / 1000.0;
	if (v->after_ready) {
		v->state = S_START; v->readyfd = rfd[0]; v->ready_deadline = v->started + v->ready_ms / 1000.0;
		LOG("%s: chali, pid %d, ready ka intezaar (%d ms tak), tab tak normal scheduler", v->name, p, v->ready_ms);
		return;
	}
	v->state = S_RUN;
	char cpu[16] = "";
	if (v->cpu >= 0) snprintf(cpu, sizeof(cpu), " CPU %d", v->cpu);
	LOG("%s: chali, pid %d%s, %s%s", v->name, p, cpu, v->policy,
	    !strcmp(v->policy, "deadline") ? " budget ok" : "");
}

static void svc_load_and_start(void)
{
	DIR *d = opendir(c_svcdir);
	if (!d) { LOG("services: %s nahi (koi service nahi)", c_svcdir); return; }
	char names[MAXSVC][64]; int nf = 0;
	struct dirent *de;
	while ((de = readdir(d)) && nf < MAXSVC) {
		size_t l = strlen(de->d_name);
		if (l > 5 && l < 64 && !strcmp(de->d_name + l - 5, ".toml")) snprintf(names[nf++], 64, "%.63s", de->d_name);
	}
	closedir(d);
	// file naam ke order mein (10-..., 20-...), taaki boot har baar ek jaisa
	for (int i = 0; i < nf; i++) for (int j = i + 1; j < nf; j++)
		if (strcmp(names[i], names[j]) > 0) { char t[64]; memcpy(t, names[i], 64); memcpy(names[i], names[j], 64); memcpy(names[j], t, 64); }
	for (int i = 0; i < nf; i++)
		if (!load_manifest(c_svcdir, names[i], &svcs[nsvc])) {
			if (find_svc(svcs[nsvc].name)) LOG("%s: naam %s dobara, chhodi", names[i], svcs[nsvc].name);
			else nsvc++;
		}
	LOG("services: %d manifest padhe (%s)", nsvc, c_svcdir);
	// "after" order: jab tak kuch shuru ho raha hai, ghoomte raho. Jo bacha = cycle ya missing.
	for (int progress = 1; progress; ) {
		progress = 0;
		for (int i = 0; i < nsvc; i++) {
			struct svc *v = &svcs[i];
			if (v->state != S_WAIT) continue;
			int ready = 1;
			for (int a = 0; a < v->nafter; a++) {
				struct svc *dep = find_svc(v->after[a]);
				if (!dep) { ready = 0; break; }
				if (dep->state == S_WAIT) { ready = 0; break; }
			}
			if (!ready) continue;
			svc_start(v);
			progress = 1;
		}
	}
	for (int i = 0; i < nsvc; i++)
		if (svcs[i].state == S_WAIT) {
			svcs[i].state = S_BLOCKED;
			LOG("%s: shuru nahi hui: 'after' wali service nahi mili ya ek doosre ka intezaar (cycle)", svcs[i].name);
		}
	write_status();
}

// waitpid se aaya pid kisi service ka ho to sambhalo. 1 = service thi.
static int svc_exited(pid_t p, int st)
{
	for (int i = 0; i < nsvc; i++) {
		struct svc *v = &svcs[i];
		if ((v->state != S_RUN && v->state != S_START) || v->pid != p) continue;
		if (v->readyfd >= 0) { close(v->readyfd); v->readyfd = -1; }
		if (v->watchdog_fd >= 0) { close(v->watchdog_fd); v->watchdog_fd = -1; }
		if (v->stopping) {                  // zl-ctl stop / restart: restart niyam nahi lagta
			v->stopping = 0; v->state = S_STOPPED;
			v->last_exit = WIFEXITED(st) ? WEXITSTATUS(st) : 128 + WTERMSIG(st);
			LOG("%s: zl-ctl se band (exit %d)", v->name, v->last_exit);
			if (v->start_after_stop) { v->start_after_stop = 0; svc_start(v); }
			write_status();
			return 1;
		}
		int fail = 1;
		if (WIFEXITED(st)) { v->last_exit = WEXITSTATUS(st); fail = v->last_exit != 0;
			LOG("%s: khatam, exit %d", v->name, v->last_exit); }
		else {
			v->last_exit = 128 + WTERMSIG(st);
			if (WTERMSIG(st) == SIGXCPU) { v->overruns++;
				LOG("%s: deadline budget se zyada maanga (SIGXCPU), overrun #%d", v->name, v->overruns); }
			else if (v->watchdog_fired) LOG("%s: watchdog ne band ki (signal %d)", v->name, WTERMSIG(st));
			else LOG("%s: signal %d se band", v->name, WTERMSIG(st));
		}
		v->state = fail ? S_FAILED : S_DONE;
		int again = !strcmp(v->restart, "always") || (fail && !strcmp(v->restart, "on-failure"));
		if (again && v->restarts < v->max_restarts) {
			v->restarts++;
			LOG("%s: dobara chala rahe (%d/%d)", v->name, v->restarts, v->max_restarts);
			struct timespec ts = { 0, 100 * 1000 * 1000 };
			nanosleep(&ts, NULL);
			svc_start(v);
		} else if (again) LOG("%s: %d restart ho chuke, ab band", v->name, v->restarts);
		write_status();
		return 1;
	}
	return 0;
}

static int vmlck_kb(pid_t pid)
{
	char path[64], line[256];
	snprintf(path, sizeof(path), "/proc/%d/status", pid);
	FILE *f = fopen(path, "re");
	int kb = -1;
	while (f && fgets(line, sizeof(line), f))
		if (!strncmp(line, "VmLck:", 6)) { kb = atoi(line + 6); break; }
	if (f) fclose(f);
	return kb;
}

// Service ne "ready TID" bheja (ya pipe band hui)
static void svc_ready(struct svc *v)
{
	char msg[64];
	ssize_t n = read(v->readyfd, msg, sizeof(msg) - 1);
	close(v->readyfd); v->readyfd = -1;
	if (n <= 0) return;                 // EOF: service ready se pehle band hui, svc_exited sambhalega
	msg[n] = 0;
	pid_t tid = v->pid;
	if (!strncmp(msg, "ready", 5) && atoi(msg + 5) > 0) tid = atoi(msg + 5);
	double ms = (uptime() - v->started) * 1000;
	int e = svc_apply_budget(v, tid);
	if (e) {
		v->state = e == EBUSY ? S_REFUSED : S_FAILED; v->err = e;
		LOG("%s: ready (%.0f ms), lekin budget nahi laga (%s): service band", v->name, ms,
		    e == EBUSY ? "kernel ne mana kiya, CPU bhara" : strerror(e));
		kill(v->pid, SIGKILL);
		write_status();
		return;
	}
	v->state = S_RUN;
	v->watchdog_deadline = uptime() + v->watchdog_ms / 1000.0;   // watchdog ready ke baad se ginta hai
	v->vmlck_kb = vmlck_kb(v->pid);
	LOG("%s: ready %.0f ms mein, thread %d pe %s budget laga%s", v->name, ms, tid, v->policy,
	    v->mlock ? (v->vmlck_kb > 0 ? ", memory lock ok" : ", memory lock NAHI hua") : "");
	write_status();
}

// main loop ke liye: ready aur watchdog pipes, aur sabse paas wala timeout.
// idx: i = ready pipe, MAXSVC + i = watchdog pipe
static int svc_poll_setup(struct pollfd *pf, int max, int *idx, int *timeout_ms)
{
	int n = 0;
	double now = uptime(), next = -1;
	for (int i = 0; i < nsvc && n < max - 1; i++) {
		struct svc *v = &svcs[i];
		if (v->state == S_START && v->readyfd >= 0) {
			pf[n].fd = v->readyfd; pf[n].events = POLLIN; pf[n].revents = 0; idx[n++] = i;
			if (next < 0 || v->ready_deadline < next) next = v->ready_deadline;
		}
		if ((v->state == S_START || v->state == S_RUN) && v->watchdog_fd >= 0) {
			pf[n].fd = v->watchdog_fd; pf[n].events = POLLIN; pf[n].revents = 0; idx[n++] = MAXSVC + i;
		}
		if (v->state == S_RUN && v->watchdog_ms > 0 && !v->watchdog_fired && (next < 0 || v->watchdog_deadline < next)) next = v->watchdog_deadline;
	}
	*timeout_ms = next < 0 ? -1 : (next <= now ? 0 : (int)((next - now) * 1000) + 1);
	return n;
}

// Service ne "zinda hoon" bheja: pipe khaali karo, watchdog ka samay aage badhao
static void svc_alive(struct svc *v)
{
	char b[64];
	ssize_t n, got = 0;
	while ((n = read(v->watchdog_fd, b, sizeof(b))) > 0) got += n;
	if (n == 0) { close(v->watchdog_fd); v->watchdog_fd = -1; }   // service ne fd band kiya: aage khabar nahi aayegi
	if (got > 0 && v->state == S_RUN) v->watchdog_deadline = uptime() + v->watchdog_ms / 1000.0;
}

static void svc_check_timeouts(void)
{
	double now = uptime();
	for (int i = 0; i < nsvc; i++) {
		struct svc *v = &svcs[i];
		if (v->state == S_RUN && v->watchdog_ms > 0 && !v->watchdog_fired && now >= v->watchdog_deadline) {
			v->watchdog_fired = 1; v->watchdog_kills++;
			LOG("%s: watchdog: %d ms se \"zinda hoon\" nahi aaya, service atki hai: band (restart niyam lagega)", v->name, v->watchdog_ms);
			kill(v->pid, SIGKILL);
			write_status();
			continue;
		}
		if (v->state != S_START || now < v->ready_deadline) continue;
		LOG("%s: %d ms mein ready nahi aaya: service band (restart niyam lagega)", v->name, v->ready_ms);
		v->ready_deadline = now + 3600;  // dobara log na ho; exit pe svc_exited sambhalega
		kill(v->pid, SIGKILL);
	}
}

// ---- control socket: /run/zl/init.sock, ek line command, jawab, band ----
#define CTL_SOCK "/run/zl/init.sock"
static int ctl_open(void)
{
	int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
	if (fd < 0) { LOG("zl-ctl socket: %s", strerror(errno)); return -1; }
	struct sockaddr_un a = { .sun_family = AF_UNIX };
	snprintf(a.sun_path, sizeof(a.sun_path), "%s", CTL_SOCK);
	unlink(CTL_SOCK);
	mode_t old = umask(077);            // socket file 0600: sirf root
	int e = bind(fd, (struct sockaddr *)&a, sizeof(a)) || listen(fd, 8);
	umask(old);
	if (e) { LOG("zl-ctl socket %s: %s", CTL_SOCK, strerror(errno)); close(fd); return -1; }
	LOG("zl-ctl socket: %s (sirf root)", CTL_SOCK);
	return fd;
}

static void ctl_handle(int lfd)
{
	int c = accept4(lfd, NULL, NULL, SOCK_CLOEXEC);
	if (c < 0) return;
	struct ucred cr; socklen_t cl = sizeof(cr);
	FILE *out = fdopen(fcntl(c, F_DUPFD_CLOEXEC, 0), "w");   // CLOEXEC: services ko ye fd na mile
	if (!out) { close(c); return; }
	if (getsockopt(c, SOL_SOCKET, SO_PEERCRED, &cr, &cl) || cr.uid != 0) {
		fprintf(out, "ERR sirf root\n"); goto done;
	}
	struct pollfd pf = { c, POLLIN, 0 };
	char line[128] = "";
	ssize_t n = 0;
	if (poll(&pf, 1, 500) == 1) n = read(c, line, sizeof(line) - 1);   // PID 1 kabhi atke nahi
	if (n <= 0) { fprintf(out, "ERR command nahi aaya\n"); goto done; }
	line[n] = 0; line[strcspn(line, "\r\n")] = 0;
	char cmd[16] = "", name[64] = "";
	sscanf(line, "%15s %63s", cmd, name);
	if (!strcmp(cmd, "status")) { print_status(out); goto done; }
	struct svc *v = name[0] ? find_svc(name) : NULL;
	if (strcmp(cmd, "start") && strcmp(cmd, "stop") && strcmp(cmd, "restart")) {
		fprintf(out, "ERR command: status | start NAME | stop NAME | restart NAME\n"); goto done;
	}
	if (!v) { fprintf(out, "ERR service \"%s\" nahi mili\n", name); goto done; }
	int live = v->state == S_RUN || v->state == S_START;
	LOG("zl-ctl: %s %s", cmd, v->name);
	if (!strcmp(cmd, "start")) {
		if (live) { fprintf(out, "OK %s pehle se chal rahi (pid %d)\n", v->name, v->pid); goto done; }
		if (v->state == S_BLOCKED) { fprintf(out, "ERR %s blocked hai ('after' theek karo)\n", v->name); goto done; }
		v->restarts = 0; v->overruns = 0;
		svc_start(v); write_status();
		fprintf(out, v->state == S_RUN || v->state == S_START ? "OK %s chali (pid %d)\n" : "ERR %s nahi chali (pid %d), log dekho\n", v->name, v->pid);
	} else {                                // stop / restart
		if (!live) {
			if (!strcmp(cmd, "restart")) { v->restarts = 0; svc_start(v); write_status();
				fprintf(out, "OK %s chali (pid %d)\n", v->name, v->pid); }
			else fprintf(out, "OK %s pehle se band (%s)\n", v->name, sname[v->state]);
			goto done;
		}
		v->stopping = 1; v->start_after_stop = !strcmp(cmd, "restart");
		kill(v->pid, SIGTERM);
		fprintf(out, "OK %s ko SIGTERM bheja (pid %d)%s\n", v->name, v->pid, v->start_after_stop ? ", phir dobara chalegi" : "");
	}
done:
	fclose(out);
	close(c);
}

int main(void)
{
	if (getpid() != 1) { fprintf(stderr, "zl-init: sirf PID 1 ke roop mein chalta hai\n"); return 1; }
	setvbuf(stderr, NULL, _IONBF, 0);
	umask(022);
	setenv("PATH", "/usr/sbin:/usr/bin:/sbin:/bin", 1);
	reboot(RB_DISABLE_CAD);             // Ctrl-Alt-Del pe kernel seedha reboot nahi, hume SIGINT aaye

	sigemptyset(&init_mask);
	sigaddset(&init_mask, SIGCHLD); sigaddset(&init_mask, SIGTERM);
	sigaddset(&init_mask, SIGINT); sigaddset(&init_mask, SIGUSR1);
	sigprocmask(SIG_BLOCK, &init_mask, NULL);
	int sfd = signalfd(-1, &init_mask, SFD_CLOEXEC);

	LOG("PID 1 shuru (ZeroLag OS)");
	mount_all();
	read_cmdline();
	rt_setup();
	svc_load_and_start();
	int cfd = ctl_open();

	int runs = 0;
	pid_t main_pid = -1;
	char *argv[] = { c_run, NULL };
	main_pid = spawn(argv, 1);
	LOG("main program: %s (pid %d), boot ka kaam %.3f s mein", c_run, main_pid, uptime());
	runs = 1;

	long reaped = 0;
	for (;;) {
		struct signalfd_siginfo si;
		// signalfd + ready pipes ek saath (poll); ready ka timeout bhi yahin
		struct pollfd pf[2 * MAXSVC + 2];
		int idx[2 * MAXSVC], tmo;
		int np = svc_poll_setup(pf + 2, 2 * MAXSVC, idx, &tmo);
		if (sfd >= 0) {
			pf[0].fd = sfd; pf[0].events = POLLIN; pf[0].revents = 0;
			pf[1].fd = cfd; pf[1].events = POLLIN; pf[1].revents = 0;   // cfd -1 = poll chhod deta hai
			int r = poll(pf, np + 2, tmo);
			if (r < 0 && errno != EINTR) LOG("poll: %s", strerror(errno));
			if (pf[1].revents & POLLIN) ctl_handle(cfd);
			for (int i = 0; i < np; i++) {
				if (!pf[i + 2].revents) continue;
				if (idx[i] >= MAXSVC) { if (svcs[idx[i] - MAXSVC].watchdog_fd == pf[i + 2].fd) svc_alive(&svcs[idx[i] - MAXSVC]); }
				else if (svcs[idx[i]].readyfd == pf[i + 2].fd) svc_ready(&svcs[idx[i]]);
			}
			svc_check_timeouts();
			if (r <= 0 || !(pf[0].revents & POLLIN)) continue;
		}
		if (sfd < 0 || read(sfd, &si, sizeof(si)) != sizeof(si)) {
			// signalfd nahi chala: purane tareeke se waitpid pe ruk jao
			int st;
			pid_t p = waitpid(-1, &st, 0);
			if (p < 0) { pause(); continue; }
			si.ssi_signo = SIGCHLD;
		}
		if (si.ssi_signo == SIGTERM) shutdown_now(RB_POWER_OFF, "SIGTERM");
		if (si.ssi_signo == SIGINT) shutdown_now(RB_AUTOBOOT, "SIGINT (reboot)");
		if (si.ssi_signo == SIGUSR1) shutdown_now(RB_HALT_SYSTEM, "SIGUSR1 (halt)");
		if (si.ssi_signo != SIGCHLD) continue;
		int st;
		pid_t p;
		while ((p = waitpid(-1, &st, WNOHANG)) > 0) {
			reaped++;
			if (svc_exited(p, st)) continue;
			if (p != main_pid) continue;
			if (WIFEXITED(st)) LOG("main program khatam: exit %d (run %d)", WEXITSTATUS(st), runs);
			else LOG("main program khatam: signal %d (run %d)", WTERMSIG(st), runs);
			if (runs <= c_respawn) {
				struct timespec ts = { 0, 200 * 1000 * 1000 };   // turant loop na bane
				nanosleep(&ts, NULL);
				main_pid = spawn(argv, 1);
				runs++;
				LOG("main program dobara (run %d of %d): pid %d", runs, c_respawn + 1, main_pid);
			} else {
				LOG("respawn khatam, ab tak %ld processes saaf kiye", reaped);
				shutdown_now(RB_POWER_OFF, "power off");
			}
		}
	}
}
