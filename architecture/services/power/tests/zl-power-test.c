/* zl-power-test: zl-powerd ki policy, nakli sysfs ped pe (PC/QEMU), phir asli /sys pe (jahan file ho).
 * Root nahi chahiye (asli /sys wala hissa root ke bina SKIP). Exit code = FAIL ki ginti. */
#define _GNU_SOURCE
#include "zl_power.h"
#include <errno.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static const char *R = "/tmp/zl-pt", *ADM = "/tmp/zl-pt.admit", *SOCK = "/tmp/zl-pt.sock", *ST = "/tmp/zl-pt.status";
static int fails; static pid_t pd;
#define CHECK(c, ...) do { if (!(c)) { printf("    FAIL: " __VA_ARGS__); printf("  (line %d)\n", __LINE__); return 1; } } while (0)
static void result(const char *name, int bad) { printf("%s %s\n", bad ? "FAIL" : "PASS", name); fails += bad; fflush(stdout); }
static void msleep(int ms) { struct timespec ts = { ms / 1000, (long)(ms % 1000) * 1000000L }; nanosleep(&ts, NULL); }
static uint64_t now_ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (uint64_t)t.tv_sec * 1000 + (uint64_t)t.tv_nsec / 1000000; }
static void mkp(const char *p) { char b[300]; snprintf(b, sizeof b, "%s", p); for (char *c = b + 1; *c; c++) if (*c == '/') { *c = 0; mkdir(b, 0755); *c = '/'; } mkdir(b, 0755); }
/* asli sysfs ki tarah ek jhatke mein (tmp + rename), taaki daemon aadhi likhi file na padhe */
static void put(const char *rel, const char *v)
{
	char p[300], t[310], d[300]; snprintf(p, sizeof p, "%s%s", R, rel); snprintf(d, sizeof d, "%s", p); *strrchr(d, '/') = 0; mkp(d);
	snprintf(t, sizeof t, "%s.tmp", p); FILE *f = fopen(t, "w"); fputs(v, f); fclose(f); rename(t, p);
}
static void get(const char *rel, char *o, size_t cap) { char p[300]; snprintf(p, sizeof p, "%s%s", R, rel); FILE *f = fopen(p, "r"); o[0] = 0; if (f) { if (fgets(o, (int)cap, f)) o[strcspn(o, "\n")] = 0; fclose(f); } }
static int is(const char *rel, const char *v) { char b[64]; get(rel, b, sizeof b); return !strcmp(b, v); }
static void admit(const char *text) { char t[64]; snprintf(t, sizeof t, "%s.tmp", ADM); FILE *f = fopen(t, "w"); fputs(text, f); fclose(f); rename(t, ADM); }
static int stop(pid_t *p, int sig) { if (!*p) return -1; kill(*p, sig); int st; waitpid(*p, &st, 0); *p = 0; return WIFEXITED(st) ? WEXITSTATUS(st) : -1; }
static int has(const char *s) { char b[4096]; return !zl_power_cmd(SOCK, "STATUS", b, sizeof b) && strstr(b, s); }
static int wait_for(const char *s, int ms) { for (int i = 0; i < ms / 20; i++) { if (has(s)) return 1; msleep(20); } return 0; }

static void tree(void)
{
	char b[300];
	for (int c = 0; c < 4; c++) {
		snprintf(b, sizeof b, "/sys/devices/system/cpu/cpu%d/power/pm_qos_resume_latency_us", c); put(b, "0\n");
		snprintf(b, sizeof b, "/sys/devices/system/cpu/cpu%d/cpufreq/cpuinfo_min_freq", c); put(b, "300000\n");
		snprintf(b, sizeof b, "/sys/devices/system/cpu/cpu%d/cpufreq/cpuinfo_max_freq", c); put(b, "2800000\n");
		snprintf(b, sizeof b, "/sys/devices/system/cpu/cpu%d/cpufreq/scaling_min_freq", c); put(b, "300000\n");
		for (int k = 0; k < 3; k++) { snprintf(b, sizeof b, "/sys/devices/system/cpu/cpu%d/cpuidle/state%d/disable", c, k); put(b, "0\n"); }
	}
	put("/sys/class/thermal/thermal_zone0/temp", "45000\n");
	put("/sys/class/thermal/thermal_zone1/temp", "50000\n");
	admit("limit 0.95 soft_limit 0.90 granted 0 denied 0 renegs 0 apply 1\n");
}
static pid_t start(void)
{
	unlink(ST);
	pid_t p = fork();
	if (!p) { char *av[] = { "zl-powerd", "--rt-cpus", "2-3", "--sysfs", (char *)R, "--admit-status", (char *)ADM, "--sock", (char *)SOCK, "--status", (char *)ST, NULL }; _exit(zl_powerd_main(11, av)); }
	for (int i = 0; i < 300 && access(ST, F_OK); i++) msleep(10);
	return p;
}
#define CPU(n, rel) "/sys/devices/system/cpu/cpu" #n "/" rel

static int t_start(void)
{
	int ok = wait_for("cpu 3 rt 1 contracts 0 state off", 2000);
	printf("    shuru: RT CPUs 2-3 pe contract nahi: state off; cpu3 qos %s, min freq %s\n", is(CPU(3, "power/pm_qos_resume_latency_us"), "0") ? "0 (kernel ki marzi)" : "?",
	       is(CPU(3, "cpufreq/scaling_min_freq"), "300000") ? "300 MHz" : "?");
	CHECK(ok && has("cpu 2 rt 1") && !has("cpu 0 rt") && is(CPU(3, "power/pm_qos_resume_latency_us"), "0") && is(CPU(3, "cpuidle/state2/disable"), "0"), "start\n");
	return 0;
}
static int t_on(void)
{
	uint64_t t0 = now_ms();
	admit("limit 0.95\ncontract 1 zl-audiod.spk hard cpu 3 300/1000 us u 0.300 pid 10 tid 11 applied 1 want 300 min 300\n");
	int ok = 0; for (int i = 0; i < 100 && !ok; i++) { ok = is(CPU(3, "power/pm_qos_resume_latency_us"), "n/a"); if (!ok) msleep(10); }
	uint64_t dt = now_ms() - t0;
	ok = ok && wait_for("cpu 3 rt 1 contracts 1 state on", 1000);        /* poora apply ho jaaye (qos, freq, idle) */
	int idle = is(CPU(3, "cpuidle/state1/disable"), "1") && is(CPU(3, "cpuidle/state2/disable"), "1") && is(CPU(3, "cpuidle/state0/disable"), "0");
	int freq = is(CPU(3, "cpufreq/scaling_min_freq"), "2800000");
	int other = is(CPU(2, "power/pm_qos_resume_latency_us"), "0") && is(CPU(0, "power/pm_qos_resume_latency_us"), "0") && is(CPU(2, "cpufreq/scaling_min_freq"), "300000");
	printf("    cpu3 pe audio contract aaya: %llu ms mein qos n/a, gehri idle states (1, 2) band %s, state0 chalu, min freq 2.8 GHz %s; cpu2 aur cpu0 nahi chhue %s\n",
	       (unsigned long long)dt, idle ? "haan" : "nahi", freq ? "haan" : "nahi", other ? "haan" : "nahi");
	CHECK(ok && idle && freq && other && dt < 500, "on\n");
	return 0;
}
static int t_off(void)
{
	admit("limit 0.95\n");
	int ok = wait_for("cpu 3 rt 1 contracts 0 state off", 1000) && is(CPU(3, "power/pm_qos_resume_latency_us"), "0");
	int rest = is(CPU(3, "cpuidle/state2/disable"), "0") && is(CPU(3, "cpufreq/scaling_min_freq"), "300000");
	printf("    contract khatam: cpu3 wapas off (qos 0, idle states chalu, min freq 300 MHz) %s\n", ok && rest ? "haan" : "nahi");
	CHECK(ok && rest && wait_for("cpu 3 rt 1 contracts 0 state off", 1000) && has("on 1 off 1"), "off\n");
	return 0;
}
static int t_two(void)
{
	admit("contract 1 a hard cpu 2 100/1000 us\ncontract 2 b firm cpu 3 100/1000 us\ncontract 3 c soft cpu 3 100/1000 us\n");
	int ok = wait_for("cpu 2 rt 1 contracts 1 state on", 1000) && wait_for("cpu 3 rt 1 contracts 2 state on", 1000);
	admit("contract 3 c soft cpu 3 100/1000 us\n");
	int still = wait_for("cpu 2 rt 1 contracts 0 state off", 1000) && wait_for("cpu 3 rt 1 contracts 1 state on", 1000);
	admit("limit 0.95\n");
	printf("    do CPUs pe teen contracts: dono on %s; cpu2 ka gaya, cpu3 pe ek bacha: cpu2 off, cpu3 on %s\n", ok ? "haan" : "nahi", still ? "haan" : "nahi");
	CHECK(ok && still, "two\n");
	return 0;
}
static int t_thermal(void)
{
	put("/sys/class/thermal/thermal_zone1/temp", "82000\n");
	int warm = wait_for("garam warnings 1", 1500);
	put("/sys/class/thermal/thermal_zone1/temp", "77000\n");
	msleep(300); int still = has("garam");
	put("/sys/class/thermal/thermal_zone1/temp", "74000\n");
	int cool = wait_for("theek", 1500);
	printf("    garmi 82 C: chetavni %s; 77 C pe abhi bhi garam (hysteresis 5) %s; 74 C pe theek %s\n", warm ? "haan" : "nahi", still ? "haan" : "nahi", cool ? "haan" : "nahi");
	CHECK(warm && still && cool && has("max 82.0"), "thermal\n");
	return 0;
}
static int t_control(void)
{
	char r[4096]; int e = zl_power_cmd(SOCK, "SCREEN off", r, sizeof r); int off = wait_for("screen off", 1000);
	pid_t p = fork();
	if (!p) { if (setuid(5555)) _exit(99); char b[4096]; _exit(zl_power_cmd(SOCK, "STATUS", b, sizeof b) == 0 && zl_power_cmd(SOCK, "SCREEN on", b, sizeof b) == -EPERM ? 0 : 1); }
	int st; waitpid(p, &st, 0);
	int skip = WIFEXITED(st) && WEXITSTATUS(st) == 99;
	zl_power_cmd(SOCK, "SCREEN on", r, sizeof r);
	printf("    SCREEN off: %s; uid 5555: STATUS OK, SCREEN mana %s\n", !e && off ? "OK" : "?", skip ? "(root nahi, SKIP)" : WIFEXITED(st) && !WEXITSTATUS(st) ? "haan" : "nahi");
	CHECK(!e && off && (skip || (WIFEXITED(st) && !WEXITSTATUS(st))), "control\n");
	return 0;
}
static int t_restore(void)
{
	admit("contract 1 a hard cpu 3 100/1000 us\n");
	wait_for("cpu 3 rt 1 contracts 1 state on", 1000);
	int ex = stop(&pd, SIGTERM);
	int back = is(CPU(3, "power/pm_qos_resume_latency_us"), "0") && is(CPU(3, "cpuidle/state1/disable"), "0") && is(CPU(3, "cpufreq/scaling_min_freq"), "300000");
	printf("    contract chalte SIGTERM: exit %d, purani values wapas %s, socket hata %s\n", ex, back ? "haan" : "nahi", access(SOCK, F_OK) ? "haan" : "nahi");
	CHECK(ex == 0 && back && access(SOCK, F_OK), "restore\n");
	return 0;
}
/* asli /sys: QEMU (aur phone) pe PM QoS file sach mein badalti hai? */
static int t_real(void)
{
	const char *q = "/sys/devices/system/cpu/cpu2/power/pm_qos_resume_latency_us";
	char before[32] = "", during[32] = "", after[32] = "";
	FILE *f = fopen(q, "r"); if (!f || geteuid()) { if (f) fclose(f); printf("    SKIP: %s nahi (ya root nahi)\n", q); return 0; }
	if (fgets(before, sizeof before, f)) before[strcspn(before, "\n")] = 0;
	fclose(f);
	admit("contract 1 a hard cpu 2 100/1000 us\n"); unlink(ST);
	pid_t p = fork();
	if (!p) { char *av[] = { "zl-powerd", "--rt-cpus", "2", "--admit-status", (char *)ADM, "--sock", (char *)SOCK, "--status", (char *)ST, NULL }; _exit(zl_powerd_main(9, av)); }
	for (int i = 0; i < 100; i++) { msleep(20); f = fopen(q, "r"); if (f) { if (fgets(during, sizeof during, f)) during[strcspn(during, "\n")] = 0; fclose(f); } if (!strcmp(during, "n/a")) break; }
	kill(p, SIGTERM); waitpid(p, NULL, 0);
	f = fopen(q, "r"); if (f) { if (fgets(after, sizeof after, f)) after[strcspn(after, "\n")] = 0; fclose(f); }
	printf("    asli /sys cpu2: pehle \"%s\", contract ke dauran \"%s\", band ke baad \"%s\"\n", before, during, after);
	CHECK(!strcmp(during, "n/a") && !strcmp(after, before), "real\n");
	return 0;
}

int main(void)
{
	setvbuf(stdout, NULL, _IOLBF, 0); signal(SIGPIPE, SIG_IGN);
	tree(); pd = start();
	result("1 shuru: RT CPUs pe contract nahi = off, housekeeping nahi chhua", t_start());
	result("2 contract aaya: gehri neend band, frequency upar, sirf usi CPU pe", t_on());
	result("3 contract gaya: sab wapas (battery)", t_off());
	result("4 do CPUs, kai contracts: har CPU apna", t_two());
	result("5 garmi: chetavni aur hysteresis", t_thermal());
	result("6 control: SCREEN, ijazat", t_control());
	result("7 SIGTERM: purani values wapas", t_restore());
	result("8 asli /sys (QEMU/phone): PM QoS sach mein badla aur wapas", t_real());
	if (pd) stop(&pd, SIGKILL);
	unlink(ADM);
	printf("%s: %d fail\n", fails ? "FAIL" : "PASS", fails);
	return fails;
}
