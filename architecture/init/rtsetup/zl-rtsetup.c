// zl-rtsetup.c: ZeroLag OS ke RT CPUs ka boot setup (zl-init ka pehla hissa)
//
// Boot line mein sirf: isolcpus=managed_irq,<RT> nohz_full=<RT> rcu_nocbs=<RT> irqaffinity=<HK>
// (bina "domain"). Baaki alagaav boot ke baad ye program karta hai:
//
//   1. cgroup v2 mount (agar pehle se nahi) aur root mein +cpuset
//   2. har RT CPU N ka apna cgroup <prefix>N: cpuset.cpus = N, cpuset.cpus.partition = root
//      (har CPU ka alag root domain = alag SCHED_DEADLINE hisaab). Wapas padh ke check.
//   3. root cgroup ke cpus.effective == housekeeping CPUs, check
//   4. unbound workqueue cpumask = housekeeping
//   5. unbound kernel threads (ek se zyada CPU wale) ki affinity = housekeeping
//   6. har IRQ ki smp_affinity_list = housekeeping (managed IRQs mana karte hain, theek hai),
//      phir --irq IRQ:CPU wale IRQs us RT CPU pe (jaise audio IRQ thread apne RT CPU pe)
//   7. check: RT CPUs pe ja sakne wale unbound kernel threads ki list
//
// Use:
//   zl-rtsetup --rt 2-3 [--hk 0-1] [--prefix zl.rt] [--cg /sys/fs/cgroup] [--irq 45:3 ...]
//   zl-rtsetup --rt 2-3 --threaded   RT cgroups "threaded": ek process ka sirf RT thread RT CPU pe,
//                                    baaki threads housekeeping pe (cgroup.threads mein tid likho)
//   zl-rtsetup --rt 2-3 --check      kuch badlo mat, sirf halat batao
//   zl-rtsetup --rt 2-3 --undo       partitions hatao (member + rmdir)
//
// Exit: 0 = sab theek, 1 = zaroori kadam fail (jaise partition root nahi bana), 2 = galat use.
// Har kadam ek line: "ok", "warn" ya "FAIL". PID 1 ke andar bhi chal sake, isliye kabhi abort nahi,
// sirf log aur exit code.
//
// Build (static, arm64): aarch64-linux-gnu-gcc -O2 -Wall -static zl-rtsetup.c -o zl-rtsetup
#define _GNU_SOURCE
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/vfs.h>
#include <unistd.h>

#ifndef CGROUP2_SUPER_MAGIC
#define CGROUP2_SUPER_MAGIC 0x63677270
#endif
#define MAXCPU 256
#define MAXIRQ 32

static const char *cgroot = "/sys/fs/cgroup", *prefix = "zl.rt";
static int nfail, nwarn, threaded;

#define LOG(kind, ...) do { printf("zl-rtsetup: %-4s ", kind); printf(__VA_ARGS__); putchar('\n'); } while (0)
#define OK(...)   LOG("ok", __VA_ARGS__)
#define WARN(...) do { nwarn++; LOG("warn", __VA_ARGS__); } while (0)
#define FAIL(...) do { nfail++; LOG("FAIL", __VA_ARGS__); } while (0)

// ---- chhote helpers ----
static int write_str(const char *path, const char *val)
{
	int fd = open(path, O_WRONLY | O_CLOEXEC);
	if (fd < 0) return -errno;
	ssize_t n = write(fd, val, strlen(val));
	int e = n < 0 ? -errno : 0;
	close(fd);
	return e;
}

static int read_str(const char *path, char *buf, size_t len)
{
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0) { buf[0] = 0; return -errno; }
	ssize_t n = read(fd, buf, len - 1);
	close(fd);
	if (n < 0) { buf[0] = 0; return -errno; }
	buf[n] = 0;
	while (n > 0 && isspace((unsigned char)buf[n - 1])) buf[--n] = 0;
	return 0;
}

// "0-1,3" -> set; galat string pe -1
static int parse_list(const char *s, cpu_set_t *set)
{
	CPU_ZERO(set);
	if (!*s) return 0;
	const char *p = s;
	while (*p) {
		char *e;
		long a = strtol(p, &e, 10), b = a;
		if (e == p || a < 0 || a >= MAXCPU) return -1;
		if (*e == '-') { p = e + 1; b = strtol(p, &e, 10); if (e == p || b < a || b >= MAXCPU) return -1; }
		for (long i = a; i <= b; i++) CPU_SET(i, set);
		if (*e == ',') e++;
		else if (*e) return -1;
		p = e;
	}
	return 0;
}

static void fmt_list(const cpu_set_t *set, char *buf, size_t len)
{
	size_t o = 0;
	buf[0] = 0;
	for (int i = 0; i < MAXCPU && o < len; i++) {
		if (!CPU_ISSET(i, set)) continue;
		int j = i;
		while (j + 1 < MAXCPU && CPU_ISSET(j + 1, set)) j++;
		o += snprintf(buf + o, len - o, "%s%d", o ? "," : "", i);
		if (j > i && o < len) o += snprintf(buf + o, len - o, "-%d", j);
		i = j;
	}
}

// hex mask, jaise CPU 0-1 -> "3" (workqueue cpumask ke liye; 64 CPU tak kaafi)
static void fmt_hex(const cpu_set_t *set, char *buf, size_t len)
{
	unsigned long long m = 0;
	for (int i = 0; i < 64; i++) if (CPU_ISSET(i, set)) m |= 1ULL << i;
	snprintf(buf, len, "%llx", m);
}

// /proc/PID/status ki ek field
static int status_field(int pid, const char *key, char *out, size_t len)
{
	char path[64], line[512];
	snprintf(path, sizeof(path), "/proc/%d/status", pid);
	FILE *f = fopen(path, "re");
	if (!f) return -1;
	size_t kl = strlen(key);
	int found = -1;
	while (fgets(line, sizeof(line), f)) {
		if (strncmp(line, key, kl) || line[kl] != ':') continue;
		char *v = line + kl + 1;
		while (*v == ' ' || *v == '\t') v++;
		v[strcspn(v, "\n")] = 0;
		snprintf(out, len, "%s", v);
		found = 0;
		break;
	}
	fclose(f);
	return found;
}

// unbound kernel thread = PPid 2 (kthreadd ke bachche) aur allowed list mein ek se zyada CPU
static int unbound_kthread(int pid, cpu_set_t *allowed, char *name, size_t nlen)
{
	char v[256];
	if (status_field(pid, "PPid", v, sizeof(v)) || strcmp(v, "2")) return 0;
	if (status_field(pid, "Cpus_allowed_list", v, sizeof(v)) || parse_list(v, allowed)) return 0;
	if (CPU_COUNT(allowed) < 2) return 0;          // per-CPU kthread: wahi rehna chahiye
	if (status_field(pid, "Name", name, nlen)) name[0] = 0;
	return 1;
}

// ---- kadam ----
static void step_cgroup_mount(void)
{
	struct statfs st;
	if (!statfs(cgroot, &st) && st.f_type == CGROUP2_SUPER_MAGIC) { OK("cgroup2 pehle se %s pe", cgroot); return; }
	mkdir(cgroot, 0755);
	if (mount("none", cgroot, "cgroup2", MS_NOSUID | MS_NODEV | MS_NOEXEC, NULL))
		FAIL("cgroup2 mount %s: %s", cgroot, strerror(errno));
	else
		OK("cgroup2 mount %s", cgroot);
	char p[256];
	snprintf(p, sizeof(p), "%s/cgroup.subtree_control", cgroot);
	int e = write_str(p, "+cpuset");
	if (e) FAIL("+cpuset: %s", strerror(-e)); else OK("root mein +cpuset");
}

static void step_partitions(const cpu_set_t *rt)
{
	char p[256], v[256];
	for (int c = 0; c < MAXCPU; c++) {
		if (!CPU_ISSET(c, rt)) continue;
		snprintf(p, sizeof(p), "%s/%s%d", cgroot, prefix, c);
		if (mkdir(p, 0755) && errno != EEXIST) { FAIL("%s banana: %s", p, strerror(errno)); continue; }
		if (threaded) {
			snprintf(p, sizeof(p), "%s/%s%d/cgroup.type", cgroot, prefix, c);
			int te = write_str(p, "threaded");
			read_str(p, v, sizeof(v));
			if (strcmp(v, "threaded")) { FAIL("%s%d cgroup.type threaded nahi bana: \"%s\" %s", prefix, c, v, te ? strerror(-te) : ""); continue; }
			OK("%s%d: threaded (sirf RT threads, process nahi)", prefix, c);
		}
		snprintf(p, sizeof(p), "%s/%s%d/cpuset.cpus", cgroot, prefix, c);
		snprintf(v, sizeof(v), "%d", c);
		int e = write_str(p, v);
		if (e) { FAIL("%s%d cpuset.cpus=%d: %s", prefix, c, c, strerror(-e)); continue; }
		snprintf(p, sizeof(p), "%s/%s%d/cpuset.cpus.partition", cgroot, prefix, c);
		e = write_str(p, "root");
		read_str(p, v, sizeof(v));
		if (e || strcmp(v, "root"))
			FAIL("%s%d partition: \"%s\"%s%s (boot line mein isolcpus=domain to nahi?)", prefix, c, v,
			     e ? ", likhna: " : "", e ? strerror(-e) : "");
		else
			OK("%s%d: CPU %d, partition root (apna root domain)", prefix, c, c);
	}
}

static void step_root_effective(const cpu_set_t *hk)
{
	char p[256], v[256], want[256];
	cpu_set_t eff;
	snprintf(p, sizeof(p), "%s/cpuset.cpus.effective", cgroot);
	read_str(p, v, sizeof(v));
	fmt_list(hk, want, sizeof(want));
	if (parse_list(v, &eff) || !CPU_EQUAL(&eff, hk))
		FAIL("root cgroup cpus.effective = \"%s\", chahiye \"%s\"", v, want);
	else
		OK("root cgroup (normal tasks) sirf CPU %s pe", v);
}

static void step_workqueue(const cpu_set_t *hk)
{
	const char *p = "/sys/devices/virtual/workqueue/cpumask";
	char want[32], v[64];
	fmt_hex(hk, want, sizeof(want));
	int e = write_str(p, want);
	read_str(p, v, sizeof(v));
	// kernel leading zeros ke saath likh sakta hai: number ke roop mein compare
	if (e || strtoull(v, NULL, 16) != strtoull(want, NULL, 16))
		FAIL("workqueue cpumask \"%s\", chahiye %s%s%s", v, want, e ? ": " : "", e ? strerror(-e) : "");
	else
		OK("unbound workqueue cpumask = %s", v);
}

static void step_kthreads(const cpu_set_t *rt, const cpu_set_t *hk)
{
	DIR *d = opendir("/proc");
	if (!d) { FAIL("/proc: %s", strerror(errno)); return; }
	int moved = 0, refused = 0;
	struct dirent *de;
	while ((de = readdir(d))) {
		int pid = atoi(de->d_name);
		cpu_set_t al, both;
		char name[64];
		if (pid <= 0 || !unbound_kthread(pid, &al, name, sizeof(name))) continue;
		CPU_AND(&both, &al, rt);
		if (!CPU_COUNT(&both)) continue;
		if (sched_setaffinity(pid, sizeof(*hk), hk)) refused++; else moved++;
	}
	closedir(d);
	// "refused" wale aksar workqueue ke rescuer/worker hote hain: wo workqueue cpumask se khud aate hain
	OK("unbound kernel threads housekeeping pe: %d bheje, %d ne mana kiya (kernel khud sambhalta hai)", moved, refused);
}

struct irqpin { int irq, cpu; };
static void step_irqs(const cpu_set_t *hk, const struct irqpin *pins, int npins)
{
	char hkl[256], p[300];
	fmt_list(hk, hkl, sizeof(hkl));
	DIR *d = opendir("/proc/irq");
	if (!d) { WARN("/proc/irq: %s", strerror(errno)); return; }
	int ok = 0, no = 0;
	struct dirent *de;
	while ((de = readdir(d))) {
		if (!isdigit((unsigned char)de->d_name[0])) continue;
		snprintf(p, sizeof(p), "/proc/irq/%s/smp_affinity_list", de->d_name);
		if (write_str(p, hkl)) no++; else ok++;
	}
	closedir(d);
	OK("IRQs housekeeping (%s) pe: %d, mana (managed ya fixed): %d", hkl, ok, no);
	for (int i = 0; i < npins; i++) {
		char v[16], got[64];
		snprintf(p, sizeof(p), "/proc/irq/%d/smp_affinity_list", pins[i].irq);
		snprintf(v, sizeof(v), "%d", pins[i].cpu);
		int e = write_str(p, v);
		read_str(p, got, sizeof(got));
		if (e || strcmp(got, v)) FAIL("IRQ %d -> CPU %d: \"%s\"%s%s", pins[i].irq, pins[i].cpu, got, e ? ": " : "", e ? strerror(-e) : "");
		else OK("IRQ %d -> RT CPU %d (iska IRQ thread bhi wahin)", pins[i].irq, pins[i].cpu);
	}
}

static void step_check(const cpu_set_t *rt)
{
	DIR *d = opendir("/proc");
	if (!d) return;
	int n = 0;
	char list[512] = "";
	size_t o = 0;
	struct dirent *de;
	while ((de = readdir(d))) {
		int pid = atoi(de->d_name);
		cpu_set_t al, both;
		char name[64];
		if (pid <= 0 || !unbound_kthread(pid, &al, name, sizeof(name))) continue;
		CPU_AND(&both, &al, rt);
		if (!CPU_COUNT(&both)) continue;
		n++;
		if (o < sizeof(list) - 80) o += snprintf(list + o, sizeof(list) - o, " %s", name);
	}
	closedir(d);
	if (n) WARN("%d unbound kernel thread abhi bhi RT CPUs pe ja sakte:%s", n, list);
	else OK("RT CPUs pe koi unbound kernel thread nahi");
}

static void step_status(const cpu_set_t *rt)
{
	char p[256], v[256];
	for (int c = 0; c < MAXCPU; c++) {
		if (!CPU_ISSET(c, rt)) continue;
		snprintf(p, sizeof(p), "%s/%s%d/cpuset.cpus.partition", cgroot, prefix, c);
		if (read_str(p, v, sizeof(v))) snprintf(v, sizeof(v), "(nahi hai)");
		if (strcmp(v, "root")) FAIL("%s%d partition: %s", prefix, c, v);
		else OK("%s%d partition: root", prefix, c);
	}
	snprintf(p, sizeof(p), "%s/cpuset.cpus.effective", cgroot);
	read_str(p, v, sizeof(v));
	LOG("info", "root cgroup cpus.effective: %s", v);
	read_str("/sys/devices/virtual/workqueue/cpumask", v, sizeof(v));
	LOG("info", "workqueue cpumask: %s", v);
}

static void step_undo(const cpu_set_t *rt)
{
	char p[256];
	for (int c = 0; c < MAXCPU; c++) {
		if (!CPU_ISSET(c, rt)) continue;
		snprintf(p, sizeof(p), "%s/%s%d/cpuset.cpus.partition", cgroot, prefix, c);
		write_str(p, "member");
		snprintf(p, sizeof(p), "%s/%s%d", cgroot, prefix, c);
		if (rmdir(p) && errno != ENOENT) FAIL("%s hatana: %s", p, strerror(errno));
		else OK("%s%d hataya", prefix, c);
	}
}

static int usage(void)
{
	fprintf(stderr, "use: zl-rtsetup --rt LIST [--hk LIST] [--prefix zl.rt] [--cg /sys/fs/cgroup]\n"
	                "                 [--irq IRQ:CPU]... [--threaded] [--check | --undo]\n");
	return 2;
}

int main(int argc, char **argv)
{
	setvbuf(stdout, NULL, _IOLBF, 0);
	cpu_set_t rt, hk, online;
	int have_rt = 0, have_hk = 0, check = 0, undo = 0, npins = 0;
	struct irqpin pins[MAXIRQ];
	for (int i = 1; i < argc; i++) {
		const char *a = argv[i], *v = i + 1 < argc ? argv[i + 1] : NULL;
		if (!strcmp(a, "--check")) { check = 1; continue; }
		if (!strcmp(a, "--undo")) { undo = 1; continue; }
		if (!strcmp(a, "--threaded")) { threaded = 1; continue; }
		if (!v) return usage();
		i++;
		if (!strcmp(a, "--rt")) { if (parse_list(v, &rt)) return usage(); have_rt = 1; }
		else if (!strcmp(a, "--hk")) { if (parse_list(v, &hk)) return usage(); have_hk = 1; }
		else if (!strcmp(a, "--prefix")) prefix = v;
		else if (!strcmp(a, "--cg")) cgroot = v;
		else if (!strcmp(a, "--irq")) {
			if (npins == MAXIRQ || sscanf(v, "%d:%d", &pins[npins].irq, &pins[npins].cpu) != 2) return usage();
			npins++;
		} else return usage();
	}
	if (!have_rt || !CPU_COUNT(&rt)) return usage();

	char buf[256];
	read_str("/sys/devices/system/cpu/online", buf, sizeof(buf));
	if (parse_list(buf, &online)) CPU_ZERO(&online);
	if (!have_hk) CPU_XOR(&hk, &online, &rt), CPU_AND(&hk, &hk, &online);
	cpu_set_t x;
	CPU_AND(&x, &rt, &hk);
	if (CPU_COUNT(&x) || !CPU_COUNT(&hk)) { fprintf(stderr, "zl-rtsetup: RT aur housekeeping CPUs alag hone chahiye, aur housekeeping khaali nahi\n"); return 2; }
	for (int i = 0; i < npins; i++)
		if (pins[i].cpu < 0 || pins[i].cpu >= MAXCPU || !CPU_ISSET(pins[i].cpu, &rt)) { fprintf(stderr, "zl-rtsetup: --irq %d:%d, CPU RT list mein nahi\n", pins[i].irq, pins[i].cpu); return 2; }

	char rl[256], hl[256];
	fmt_list(&rt, rl, sizeof(rl)); fmt_list(&hk, hl, sizeof(hl));
	LOG("info", "RT CPUs %s, housekeeping %s, cgroup %s/%s<N>", rl, hl, cgroot, prefix);

	if (check) { step_status(&rt); step_check(&rt); }
	else if (undo) step_undo(&rt);
	else {
		step_cgroup_mount();
		if (!nfail) step_partitions(&rt);
		if (!nfail) step_root_effective(&hk);
		step_workqueue(&hk);
		step_kthreads(&rt, &hk);
		step_irqs(&hk, pins, npins);
		step_check(&rt);
	}
	LOG(nfail ? "FAIL" : "done", "%d fail, %d warn", nfail, nwarn);
	return nfail ? 1 : 0;
}
