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
#include <sys/ioctl.h>
#include <sys/mount.h>
#include <sys/reboot.h>
#include <sys/signalfd.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define RTSETUP "/usr/bin/zl-rtsetup"

static FILE *blog;                         // /run/zl/boot.log (mount ke baad)
static char c_rt[128], c_hk[128], c_run[256] = "/bin/sh";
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

	int runs = 0;
	pid_t main_pid = -1;
	char *argv[] = { c_run, NULL };
	main_pid = spawn(argv, 1);
	LOG("main program: %s (pid %d), boot ka kaam %.3f s mein", c_run, main_pid, uptime());
	runs = 1;

	long reaped = 0;
	for (;;) {
		struct signalfd_siginfo si;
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
