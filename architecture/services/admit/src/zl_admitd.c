/* zl_admitd.c: zl-admitd (Layer 8) pehla version: RT contract ka admission.
 *
 * Hisaab (har RT CPU ka apna, kyunki har RT CPU ka apna cpuset root partition = apna DL root domain):
 *   u = runtime / period. CPU pe sum(u) <= limit (default 0.95: kernel ka fair_server 5% leta hai).
 *   soft contract sirf soft_limit (default 0.80) tak, taaki firm/hard ke liye jagah bache.
 *   IRQ wale RT CPU pe (audio/touch IRQ threads) sirf chhote jobs (runtime <= irq_max_runtime_us),
 *   kyunki DL task FIFO IRQ threads ko rok deta hai (results/2026-12-27-irq-thread-dl.md).
 *   CPU chunna: jahan fit ho, unme sabse khaali (kaam failao).
 * Hardware: har stream "node@rate" hwmap.toml ke rate_hz_max ke andar. Sensitive node = token chahiye.
 * Thermal: koi zone thermal_max_c se garam = naye firm/soft mana (hard chalta hai), aur chalte soft contracts
 * apne min_runtime tak kam (RENEG). thermal_max_c - hyst se neeche aane pe wapas.
 * Mana pe counter-offer: sabse khaali CPU pe isi period mein kitna runtime, ya isi runtime pe kitna period.
 * --apply: kernel pe bhi lagao: app ka process cgroup zl.rtN mein, thread pe SCHED_DEADLINE. Kernel EBUSY
 * de (koi aur DL task bhi us CPU pe) to DENY why=kernel. Socket band = contracts khatam (thread SCHED_OTHER).
 */
#define _GNU_SOURCE
#include "zl_admit.h"
#include "zl_hw.h"
#include "../../../init/zl-init/zl_service.h"
#include <dirent.h>
#include <stdarg.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <poll.h>
#include <sched.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#define MAX_CPUS 16
#define MAX_CONTRACTS 128
#define MAX_CLIENTS 64

struct contract {
	int      used, client;
	uint32_t id, runtime, deadline, period;
	uint32_t want_rt, min_rt;              /* maanga runtime; soft ko renegotiation mein kitna tak kam kar sakte */
	int      cls, cpu, applied, pending;   /* pending: cgroup mein daala, APPLY ka intezaar */
	int      threaded;                     /* sirf ye thread RT cgroup mein (cgroup.threads) */
	double   u;
	pid_t    pid, tid;
	uid_t    uid;
	char     name[32];
};
struct client { int fd; pid_t pid; uid_t uid; };

static struct {
	int      cpus[MAX_CPUS], n_cpus;
	double   limit, soft_limit, used[MAX_CPUS];
	double   ext[MAX_CPUS]; int ext_n[MAX_CPUS];   /* kernel mein zl-admitd ke bahar ke DL tasks (zl-init services wagairah) */
	int      no_scan;
	int      irq_cpu; uint32_t irq_max_runtime;
	const char *sock, *status, *hwmap, *thermal_dir, *cg, *prefix;
	double   thermal_max_c, thermal_hyst_c, temp;
	int      hot;                          /* garam: soft contracts min pe, regrow band */
	int      apply;
	struct zl_hw_node_cfg nodes[ZL_HW_MAX_NODES]; int n_nodes;
	struct contract c[MAX_CONTRACTS];
	struct client cl[MAX_CLIENTS];
	uint32_t next_id;
	uint64_t granted, denied, renegs;
} D;

static volatile sig_atomic_t g_stop;
static void on_sig(int s) { (void)s; g_stop = 1; }
static const char *cls_name[] = { "hard", "firm", "soft" };

struct sched_attr_k { uint32_t size, sched_policy; uint64_t sched_flags; int32_t sched_nice; uint32_t sched_priority;
                      uint64_t sched_runtime, sched_deadline, sched_period; };

static int set_dl(pid_t tid, uint32_t rt, uint32_t dl, uint32_t per)
{
	struct sched_attr_k a = { .size = sizeof a, .sched_policy = 6 /* SCHED_DEADLINE */,
	                          .sched_runtime = (uint64_t)rt * 1000, .sched_deadline = (uint64_t)dl * 1000, .sched_period = (uint64_t)per * 1000 };
	return syscall(SYS_sched_setattr, tid, &a, 0) ? -errno : 0;
}
static void set_other(pid_t tid)
{
	struct sched_attr_k a = { .size = sizeof a, .sched_policy = 0 };
	syscall(SYS_sched_setattr, tid, &a, 0);
}

static double thermal_max(void)
{
	DIR *d = opendir(D.thermal_dir);
	if (!d) return -1000;
	double mx = -1000; struct dirent *e;
	while ((e = readdir(d))) {
		if (strncmp(e->d_name, "thermal_zone", 12)) continue;
		char p[512]; snprintf(p, sizeof p, "%s/%s/temp", D.thermal_dir, e->d_name);
		FILE *f = fopen(p, "re"); if (!f) continue;
		long t; if (fscanf(f, "%ld", &t) == 1 && t / 1000.0 > mx) mx = t / 1000.0;
		fclose(f);
	}
	closedir(d);
	return mx;
}

/* zl-rtsetup --threaded: RT cgroup "threaded" hai to sirf contract wala thread jaata hai (cgroup.threads),
 * process ke baaki threads housekeeping pe rehte hain, aur ek process ke threads alag RT CPUs pe ho sakte. */
static int cg_threaded(int cpu)
{
	char p[256], v[32] = "";
	snprintf(p, sizeof p, "%s/%s%d/cgroup.type", D.cg, D.prefix, cpu);
	FILE *f = fopen(p, "re"); if (!f) return 0;
	if (!fgets(v, sizeof v, f)) v[0] = 0;
	fclose(f);
	return !strncmp(v, "threaded", 8);
}
static int cg_write(const char *dir, const char *file, pid_t id)
{
	char p[256], b[16]; snprintf(p, sizeof p, "%s/%s", dir, file);
	int fd = open(p, O_WRONLY | O_CLOEXEC);
	int l = snprintf(b, sizeof b, "%d", (int)id);
	int ok = fd >= 0 && write(fd, b, (size_t)l) == l, er = errno;
	if (fd >= 0) close(fd);
	return ok ? 0 : -er;
}

static int cpu_idx(int cpu) { for (int i = 0; i < D.n_cpus; i++) if (D.cpus[i] == cpu) return i; return -1; }
static double tot(int i) { return D.used[i] + D.ext[i]; }

/* Kernel hi asli hisaab hai: /proc ke saare threads mein jo SCHED_DEADLINE pe hain aur hamare contract nahi
 * (zl-init ke budget wale services, ya koi aur), unka runtime/period us RT CPU pe gino. Root partition ek
 * CPU ka hai, isliye DL thread ki affinity = uska CPU. Cold path: sirf ADMIT, LIST aur status pe. */
static void scan_kernel(void)
{
	for (int i = 0; i < D.n_cpus; i++) { D.ext[i] = 0; D.ext_n[i] = 0; }
	if (D.no_scan) return;
	DIR *pd = opendir("/proc");
	if (!pd) return;
	struct dirent *pe;
	while ((pe = readdir(pd))) {
		if (pe->d_name[0] < '0' || pe->d_name[0] > '9') continue;
		char tp[320]; snprintf(tp, sizeof tp, "/proc/%s/task", pe->d_name);
		DIR *td = opendir(tp);
		if (!td) continue;
		struct dirent *te;
		while ((te = readdir(td))) {
			if (te->d_name[0] < '0' || te->d_name[0] > '9') continue;
			pid_t tid = (pid_t)atoi(te->d_name);
			int ours = 0;
			for (int i = 0; i < MAX_CONTRACTS; i++) if (D.c[i].used && D.c[i].applied && D.c[i].tid == tid) ours = 1;
			if (ours) continue;
			struct sched_attr_k a = { .size = sizeof a };
			if (syscall(SYS_sched_getattr, tid, &a, sizeof a, 0) || a.sched_policy != 6 || !a.sched_period) continue;
			cpu_set_t cs; CPU_ZERO(&cs);
			if (sched_getaffinity(tid, sizeof cs, &cs) || CPU_COUNT(&cs) != 1) continue;
			for (int i = 0; i < D.n_cpus; i++)
				if (CPU_ISSET(D.cpus[i], &cs)) { D.ext[i] += (double)a.sched_runtime / (double)a.sched_period; D.ext_n[i]++; }
		}
		closedir(td);
	}
	closedir(pd);
}

static int cpu_line(char *b, size_t cap, int i)
{
	int o = snprintf(b, cap, "cpu %d used %.3f free %.3f", D.cpus[i], tot(i), D.limit - tot(i));
	if (D.ext_n[i]) o += snprintf(b + o, cap - (size_t)o, " kernel_other %.3f (%d DL tasks)", D.ext[i], D.ext_n[i]);
	if (D.cpus[i] == D.irq_cpu) o += snprintf(b + o, cap - (size_t)o, " irq");
	o += snprintf(b + o, cap - (size_t)o, "\n");
	return o;
}

static void write_status(void)
{
	if (!D.status) return;
	char tmp[256]; snprintf(tmp, sizeof tmp, "%s.tmp", D.status);
	FILE *f = fopen(tmp, "we"); if (!f) return;
	fprintf(f, "limit %.2f soft_limit %.2f granted %llu denied %llu renegs %llu apply %d\n", D.limit, D.soft_limit,
	        (unsigned long long)D.granted, (unsigned long long)D.denied, (unsigned long long)D.renegs, D.apply);
	if (D.temp > -999) fprintf(f, "thermal %.1f C had %.1f hyst %.1f %s\n", D.temp, D.thermal_max_c, D.thermal_hyst_c, D.hot ? "garam" : "theek");
	for (int i = 0; i < D.n_cpus; i++) { char l[160]; cpu_line(l, sizeof l, i); fputs(l, f); }
	for (int i = 0; i < MAX_CONTRACTS; i++) if (D.c[i].used)
		fprintf(f, "contract %u %s %s cpu %d %u/%u us u %.3f pid %d tid %d applied %d want %u min %u\n", D.c[i].id, D.c[i].name, cls_name[D.c[i].cls],
		        D.c[i].cpu, D.c[i].runtime, D.c[i].period, D.c[i].u, (int)D.c[i].pid, (int)D.c[i].tid, D.c[i].applied, D.c[i].want_rt, D.c[i].min_rt);
	fclose(f);
	rename(tmp, D.status);
}

static void regrow(int cpu);
static void release(struct contract *k)
{
	int i = cpu_idx(k->cpu);
	if (i >= 0) { D.used[i] -= k->u; if (D.used[i] < 1e-9) D.used[i] = 0; }
	if (k->applied) {
		char p[64]; snprintf(p, sizeof p, "/proc/%d/task/%d", (int)k->pid, (int)k->tid);
		if (!access(p, F_OK)) set_other(k->tid);
	}
	if (k->threaded) {                                   /* thread wapas housekeeping (root cgroup) pe */
		char p[64]; snprintf(p, sizeof p, "/proc/%d/task/%d", (int)k->pid, (int)k->tid);
		if (!access(p, F_OK)) cg_write(D.cg, "cgroup.threads", k->tid);
	}
	k->used = 0;
	regrow(k->cpu);
}

/* line se "key=value"; NULL = nahi */
static const char *kv(char *const *w, int n, const char *key)
{
	size_t l = strlen(key);
	for (int i = 0; i < n; i++) if (!strncmp(w[i], key, l) && w[i][l] == '=') return w[i] + l + 1;
	return NULL;
}

static int reply(int fd, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static int reply(int fd, const char *fmt, ...)
{
	char b[ZL_ADMIT_MSG]; va_list ap; va_start(ap, fmt); int n = vsnprintf(b, sizeof b, fmt, ap); va_end(ap);
	if (n >= (int)sizeof b) n = sizeof b - 1;
	return send(fd, b, (size_t)n, MSG_NOSIGNAL | MSG_DONTWAIT) < 0 ? -errno : 0;
}

static void deny(int fd, const char *why, const char *extra, const char *fmt, ...) __attribute__((format(printf, 4, 5)));
static void deny(int fd, const char *why, const char *extra, const char *fmt, ...)
{
	char r[200]; va_list ap; va_start(ap, fmt); vsnprintf(r, sizeof r, fmt, ap); va_end(ap);
	for (char *p = r; *p; p++) if (*p == '"') *p = '\'';
	D.denied++;
	reply(fd, "DENY why=%s reason=\"%s\"%s%s", why, r, extra && *extra ? " " : "", extra ? extra : "");
}

/* ---------- renegotiation: hard/firm ke liye soft contracts ko unke min tak kam karna ---------- */
static void notify(struct contract *k, const char *why)
{
	char m[160];
	int l = snprintf(m, sizeof m, "RENEG id=%u runtime_us=%u period_us=%u want_us=%u reason=\"%s\"", k->id, k->runtime, k->period, k->want_rt, why);
	if (k->client >= 0 && D.cl[k->client].fd >= 0) send(D.cl[k->client].fd, m, (size_t)l, MSG_NOSIGNAL | MSG_DONTWAIT);
}
static int set_runtime(struct contract *k, uint32_t rt)
{
	if (k->applied) {
		int e = set_dl(k->tid, rt, k->deadline, k->period);
		if (e) return e;
	}
	int i = cpu_idx(k->cpu);
	double nu = (double)rt / k->period;
	if (i >= 0) { D.used[i] += nu - k->u; if (D.used[i] < 1e-9) D.used[i] = 0; }
	k->runtime = rt; k->u = nu;
	return 0;
}
/* CPU i pe soft contracts kitna chhod sakte hain */
static double shrinkable(int i)
{
	double a = 0;
	for (int j = 0; j < MAX_CONTRACTS; j++) {
		struct contract *k = &D.c[j];
		if (k->used && !k->pending && k->cls == ZL_CLASS_SOFT && k->cpu == D.cpus[i] && k->runtime > k->min_rt)
			a += (double)(k->runtime - k->min_rt) / k->period;
	}
	return a;
}
/* CPU i pe need jitni jagah banao: sabse bade (chhod sakne wale) soft pehle */
static int shrink(int i, double need, uint32_t for_id, const char *for_name)
{
	char why[96]; snprintf(why, sizeof why, "%s (contract %u) ke liye jagah", for_name, for_id);
	while (need > 1e-9) {
		struct contract *b = NULL; double bf = 0;
		for (int j = 0; j < MAX_CONTRACTS; j++) {
			struct contract *k = &D.c[j];
			if (!k->used || k->pending || k->cls != ZL_CLASS_SOFT || k->cpu != D.cpus[i] || k->runtime <= k->min_rt) continue;
			double f = (double)(k->runtime - k->min_rt) / k->period;
			if (f > bf) { bf = f; b = k; }
		}
		if (!b) return -1;
		double take = bf < need ? bf : need;
		uint32_t take_us = (uint32_t)ceil(take * b->period - 1e-6);
		uint32_t nrt = b->runtime > take_us ? b->runtime - take_us : 0;
		if (nrt < b->min_rt) nrt = b->min_rt;
		double got = (double)(b->runtime - nrt) / b->period;
		if (set_runtime(b, nrt)) return -1;              /* kernel ne kam karna mana kiya (hota nahi) */
		D.renegs++;
		notify(b, why);
		need -= got;
	}
	return 0;
}
/* contract gaya: CPU ke kam kiye hue soft contracts ko jitna ho sake wapas badhao */
static const char *regrow_why;            /* NULL = "jagah wapas" */
static void regrow(int cpu)
{
	int i = cpu_idx(cpu);
	if (i < 0 || D.hot) return;            /* garam phone pe soft wapas nahi badhte */
	scan_kernel();
	for (int j = 0; j < MAX_CONTRACTS; j++) {
		struct contract *k = &D.c[j];
		if (!k->used || k->pending || k->cls != ZL_CLASS_SOFT || k->cpu != cpu || k->runtime >= k->want_rt) continue;
		double fr = D.limit - tot(i);
		if (fr <= 1e-9) break;
		uint32_t add = (uint32_t)floor(fr * k->period + 1e-6), nrt = k->runtime + add;
		if (nrt > k->want_rt) nrt = k->want_rt;
		if (nrt <= k->runtime || set_runtime(k, nrt)) continue;
		D.renegs++;
		notify(k, regrow_why ? regrow_why : nrt == k->want_rt ? "jagah wapas: poora maanga mila" : "jagah wapas: thoda");
	}
}

/* har 500 ms: garam hua to saare soft contracts min pe; thanda (had - hyst) to wapas */
static void write_status(void);
static void thermal_tick(void)
{
	double t = thermal_max();
	D.temp = t;
	if (t <= -999) return;
	char why[64];
	if (!D.hot && t >= D.thermal_max_c) {
		D.hot = 1;
		snprintf(why, sizeof why, "phone garam (%.1f C): soft contracts min pe", t);
		for (int j = 0; j < MAX_CONTRACTS; j++) {
			struct contract *k = &D.c[j];
			if (!k->used || k->pending || k->cls != ZL_CLASS_SOFT || k->runtime <= k->min_rt) continue;
			if (set_runtime(k, k->min_rt)) continue;
			D.renegs++; notify(k, why);
		}
		write_status();
	} else if (D.hot && t < D.thermal_max_c - D.thermal_hyst_c) {
		D.hot = 0;
		snprintf(why, sizeof why, "phone thanda (%.1f C): budget wapas", t);
		regrow_why = why;
		scan_kernel();
		for (int i = 0; i < D.n_cpus; i++) regrow(D.cpus[i]);
		regrow_why = NULL;
		write_status();
	}
}

static void do_admit(int ci, char **w, int n)
{
	struct client *cl = &D.cl[ci];
	const char *v;
	char name[32] = "app";
	if ((v = kv(w, n, "name"))) snprintf(name, sizeof name, "%s", v);
	int cls = ZL_CLASS_FIRM;
	if ((v = kv(w, n, "class"))) { cls = !strcmp(v, "hard") ? 0 : !strcmp(v, "firm") ? 1 : !strcmp(v, "soft") ? 2 : -1; }
	uint32_t rt = (v = kv(w, n, "runtime_us")) ? (uint32_t)strtoul(v, NULL, 10) : 0;
	uint32_t per = (v = kv(w, n, "period_us")) ? (uint32_t)strtoul(v, NULL, 10) : 0;
	uint32_t dl = (v = kv(w, n, "deadline_us")) ? (uint32_t)strtoul(v, NULL, 10) : per;
	pid_t tid = (v = kv(w, n, "tid")) ? (pid_t)atoi(v) : 0;
	uint32_t min_rt = (v = kv(w, n, "min_runtime_us")) ? (uint32_t)strtoul(v, NULL, 10) : rt;
	if (cls < 0) { deny(cl->fd, "bad", NULL, "class hard, firm ya soft"); return; }
	if (!min_rt || min_rt > rt) { deny(cl->fd, "bad", NULL, "min_runtime_us 1 .. runtime_us hona chahiye (mila %u, runtime %u)", min_rt, rt); return; }
	if (!rt || per < 100 || per > 1000000 || rt > dl || dl > per) {
		deny(cl->fd, "bad", NULL, "chahiye: 0 < runtime <= deadline <= period, period 100 us .. 1 s (mila %u/%u/%u)", rt, dl, per); return;
	}
	/* hardware */
	char token[64] = "";
	for (int i = 0; i < n; i++) {
		if (strncmp(w[i], "stream=", 7)) continue;
		char node[64]; snprintf(node, sizeof node, "%s", w[i] + 7);
		char *at = strchr(node, '@'); uint32_t rate = 0;
		if (at) { *at = 0; rate = (uint32_t)strtoul(at + 1, NULL, 10); }
		int f = -1;
		for (int k = 0; k < D.n_nodes; k++) if (!strcmp(D.nodes[k].path, node)) f = k;
		if (f < 0) { deny(cl->fd, "no_node", NULL, "%s hardware tree mein nahi", node); return; }
		if (rate > D.nodes[f].rate_hz_max) {
			char ex[96]; snprintf(ex, sizeof ex, "offer_rate_hz=%u node=%s", D.nodes[f].rate_hz_max, node);
			deny(cl->fd, "hw_rate", ex, "%s %u Hz tak hi de sakta hai, %u maanga", node, D.nodes[f].rate_hz_max, rate); return;
		}
		if (D.nodes[f].sensitive && !token[0]) snprintf(token, sizeof token, "%s", node);
	}
	/* thermal */
	double t = thermal_max();
	if (cls != ZL_CLASS_HARD && t > -999 && t >= D.thermal_max_c) {
		deny(cl->fd, "thermal", NULL, "phone garam hai (%.1f C, had %.1f C): abhi sirf hard contracts", t, D.thermal_max_c); return;
	}
	scan_kernel();
	/* CPU: jahan fit ho, unme sabse khaali (hamare contracts + kernel ke baaki DL tasks). Kernel pe lage contracts: ek process ke saare ek hi CPU pe
	   (process ek hi cgroup zl.rtN mein reh sakta hai, aur DL task ka root domain badalna galat) */
	double u = (double)rt / per, lim = cls == ZL_CLASS_SOFT ? D.soft_limit : D.limit;
	int best = -1, irq_block = 0, same = -1;
	if (D.apply && tid && !cg_threaded(D.cpus[0]))   /* threaded: ek process ke threads alag CPUs pe chal sakte */
		for (int i = 0; i < MAX_CONTRACTS; i++) if (D.c[i].used && D.c[i].applied && D.c[i].pid == cl->pid) same = D.c[i].cpu;
	for (int i = 0; i < D.n_cpus; i++) {
		if (same >= 0 && D.cpus[i] != same) continue;
		if (D.cpus[i] == D.irq_cpu && rt > D.irq_max_runtime) { if (tot(i) + u <= lim + 1e-9) irq_block = 1; continue; }
		if (tot(i) + u > lim + 1e-9) continue;
		if (best < 0 || tot(i) < tot(best)) best = i;
	}
	int reneg = -1; double reneg_need = 0;
	if (best < 0 && cls != ZL_CLASS_SOFT) {
		/* renegotiation: kisi CPU pe soft contracts apne min tak kam hon to fit? (sabse kam chhedna) */
		for (int i = 0; i < D.n_cpus; i++) {
			if (same >= 0 && D.cpus[i] != same) continue;
			if (D.cpus[i] == D.irq_cpu && rt > D.irq_max_runtime) continue;
			double need = tot(i) + u - lim;
			if (need > 0 && shrinkable(i) + 1e-9 >= need && (reneg < 0 || need < reneg_need)) { reneg = i; reneg_need = need; }
		}
		if (reneg >= 0) best = reneg;
	}
	if (best < 0) {
		/* counter-offer: sabse zyada khaali CPU (IRQ niyam ke saath) */
		double fr = 0; int oc = -1;
		for (int i = 0; i < D.n_cpus; i++) {
			double f = lim - tot(i);
			if (D.cpus[i] == D.irq_cpu && f * per > D.irq_max_runtime) f = (double)D.irq_max_runtime / per;
			if (f > fr) { fr = f; oc = D.cpus[i]; }
		}
		char ex[128] = "";
		uint32_t orun = fr > 0 ? (uint32_t)floor(fr * per + 1e-6) : 0, oper = fr > 0 ? (uint32_t)ceil(rt / fr - 1e-6) : 0;
		if (orun >= 10 && oper <= 1000000) snprintf(ex, sizeof ex, "offer_runtime_us=%u offer_period_us=%u offer_cpu=%d", orun, oper, oc);
		if (irq_block)
			deny(cl->fd, "cpu", ex, "%u us bada job IRQ wale CPU %d pe nahi (had %u us), baaki RT CPUs bhare", rt, D.irq_cpu, D.irq_max_runtime);
		else
			deny(cl->fd, "cpu", ex, "kisi RT CPU pe %.3f ki jagah nahi (%s ki had %.2f)", u, cls_name[cls], lim);
		return;
	}
	int slot = -1;
	for (int i = 0; i < MAX_CONTRACTS; i++) if (!D.c[i].used) { slot = i; break; }
	if (slot < 0) { deny(cl->fd, "full", NULL, "%d se zyada contracts nahi", MAX_CONTRACTS); return; }
	struct contract *k = &D.c[slot];
	memset(k, 0, sizeof *k);
	k->client = ci; k->runtime = rt; k->deadline = dl; k->period = per; k->cls = cls; k->cpu = D.cpus[best]; k->u = u;
	k->pid = cl->pid; k->uid = cl->uid; k->tid = tid;
	snprintf(k->name, sizeof k->name, "%s", name);
	if (D.apply && tid) {
		char p[256]; snprintf(p, sizeof p, "/proc/%d/task/%d", (int)cl->pid, (int)tid);
		if (access(p, F_OK)) { deny(cl->fd, "bad", NULL, "thread %d tumhare process %d ka nahi", (int)tid, (int)cl->pid); return; }
		char dir[200]; snprintf(dir, sizeof dir, "%s/%s%d", D.cg, D.prefix, k->cpu);
		k->threaded = cg_threaded(k->cpu);
		int er = k->threaded ? cg_write(dir, "cgroup.threads", tid) : cg_write(dir, "cgroup.procs", cl->pid);
		if (er) { deny(cl->fd, "kernel", NULL, "cgroup %s%d mein nahi daal paya: %s", D.prefix, k->cpu, strerror(-er)); return; }
		/* SCHED_DEADLINE abhi nahi: kernel thread ke *abhi ke* CPU ka root domain dekhta hai, aur soya hua
		   thread purane (housekeeping) CPU pe hai = EPERM. Client naye CPU pe aa ke APPLY bhejta hai. */
		k->pending = 1;
	}
	k->want_rt = rt; k->min_rt = min_rt;
	k->used = 1; k->id = ++D.next_id;
	if (reneg >= 0 && shrink(best, reneg_need, k->id, name)) {          /* hota nahi: shrinkable() ne dekh liya tha */
		k->used = 0; deny(cl->fd, "cpu", NULL, "soft contracts kam nahi ho paaye"); return;
	}
	D.used[best] += u;
	if (k->pending) { reply(cl->fd, "MOVED id=%u cpu=%d", k->id, k->cpu); write_status(); return; }
	D.granted++;
	reply(cl->fd, "GRANT id=%u cpu=%d util=%.3f applied=%d%s%s", k->id, k->cpu, tot(best), k->applied, token[0] ? " token=" : "", token);
	write_status();
}

static void handle(int ci, char *msg)
{
	char *w[32]; int n = 0;
	for (char *s = strtok(msg, " \n"); s && n < 32; s = strtok(NULL, " \n")) w[n++] = s;
	int fd = D.cl[ci].fd;
	if (!n) { deny(fd, "bad", NULL, "khaali message"); return; }
	if (!strcmp(w[0], "ADMIT")) { do_admit(ci, w + 1, n - 1); return; }
	if (!strcmp(w[0], "APPLY")) {
		const char *v = kv(w + 1, n - 1, "id"); uint32_t id = v ? (uint32_t)strtoul(v, NULL, 10) : 0;
		struct contract *k = NULL;
		for (int i = 0; i < MAX_CONTRACTS; i++) if (D.c[i].used && D.c[i].pending && D.c[i].id == id && D.c[i].client == ci) k = &D.c[i];
		if (!k) { deny(fd, "bad", NULL, "id %u ka APPLY baaki nahi", id); return; }
		int e = set_dl(k->tid, k->runtime, k->deadline, k->period);
		k->pending = 0;
		if (e) {
			int cpu = k->cpu;
			release(k); write_status();
			deny(fd, "kernel", NULL, "kernel ne SCHED_DEADLINE mana kiya: %s (CPU %d pe koi aur DL task, ya thread CPU %d pe nahi)",
			     strerror(-e), cpu, cpu);
			return;
		}
		k->applied = 1; D.granted++;
		int i = cpu_idx(k->cpu);
		reply(fd, "GRANT id=%u cpu=%d util=%.3f applied=1", k->id, k->cpu, i >= 0 ? tot(i) : 0);
		write_status();
		return;
	}
	if (!strcmp(w[0], "RELEASE")) {
		const char *v = kv(w + 1, n - 1, "id"); uint32_t id = v ? (uint32_t)strtoul(v, NULL, 10) : 0;
		for (int i = 0; i < MAX_CONTRACTS; i++)
			if (D.c[i].used && D.c[i].id == id && D.c[i].client == ci) { release(&D.c[i]); reply(fd, "OK"); write_status(); return; }
		reply(fd, "ERR id=%u tumhara contract nahi", id); return;
	}
	if (!strcmp(w[0], "LIST")) {
		char b[ZL_ADMIT_MSG]; int o = 0;
		scan_kernel();
		for (int i = 0; i < D.n_cpus && o < (int)sizeof b - 160; i++) o += cpu_line(b + o, sizeof b - (size_t)o, i);
		for (int i = 0; i < MAX_CONTRACTS && o < (int)sizeof b - 100; i++) if (D.c[i].used)
		{
			struct contract *k = &D.c[i];
			o += snprintf(b + o, sizeof b - (size_t)o, "contract %u %s %s cpu %d %u/%u us", k->id, k->name, cls_name[k->cls], k->cpu, k->runtime, k->period);
			if (k->runtime != k->want_rt) o += snprintf(b + o, sizeof b - (size_t)o, " (maanga %u, kam kiya)", k->want_rt);
			else if (k->min_rt != k->want_rt) o += snprintf(b + o, sizeof b - (size_t)o, " (min %u)", k->min_rt);
			o += snprintf(b + o, sizeof b - (size_t)o, "\n");
		}
		send(fd, b, (size_t)o, MSG_NOSIGNAL | MSG_DONTWAIT);
		return;
	}
	deny(fd, "bad", NULL, "anjaan command %.20s", w[0]);
}

static void drop(int ci)
{
	for (int i = 0; i < MAX_CONTRACTS; i++) if (D.c[i].used && D.c[i].client == ci) release(&D.c[i]);
	close(D.cl[ci].fd); D.cl[ci].fd = -1;
	write_status();
}

static int parse_cpus(const char *s)
{
	D.n_cpus = 0;
	char b[64]; snprintf(b, sizeof b, "%s", s);
	for (char *t = strtok(b, ","); t; t = strtok(NULL, ",")) {
		int a, z; if (sscanf(t, "%d-%d", &a, &z) != 2) { a = z = atoi(t); }
		for (int c = a; c <= z && D.n_cpus < MAX_CPUS; c++) D.cpus[D.n_cpus++] = c;
	}
	return D.n_cpus ? 0 : -1;
}

static int usage(void)
{
	fprintf(stderr, "zl-admitd --rt-cpus 2-3 [--limit 0.95] [--soft-limit 0.80] [--irq-cpu C --irq-max-runtime-us N]\n"
	                "           [--hwmap F] [--thermal-dir D] [--thermal-max-c 85] [--thermal-hyst-c 5] [--apply [--cg /sys/fs/cgroup] [--prefix zl.rt]]\n"
	                "           [--no-kernel-scan] [--sock P] [--status F]\n");
	return 2;
}

int zl_admitd_main(int argc, char **argv)
{
	memset(&D, 0, sizeof D);
	D.limit = 0.95; D.soft_limit = 0.80; D.irq_cpu = -1; D.irq_max_runtime = 500; D.thermal_max_c = 85; D.thermal_hyst_c = 5; D.temp = -1000;
	D.sock = ZL_ADMIT_SOCK; D.status = ZL_ADMIT_STATUS; D.hwmap = "/etc/zl/hwmap.toml"; D.thermal_dir = "/sys/class/thermal";
	D.cg = "/sys/fs/cgroup"; D.prefix = "zl.rt";
	const char *cpus = NULL;
	for (int i = 1; i < argc; i++) {
		const char *k = argv[i], *v = i + 1 < argc ? argv[i + 1] : NULL;
		if (!strcmp(k, "--apply")) { D.apply = 1; continue; }
		if (!strcmp(k, "--no-kernel-scan")) { D.no_scan = 1; continue; }
		if (!v) return usage();
		i++;
		if (!strcmp(k, "--rt-cpus")) cpus = v;
		else if (!strcmp(k, "--limit")) D.limit = atof(v);
		else if (!strcmp(k, "--soft-limit")) D.soft_limit = atof(v);
		else if (!strcmp(k, "--irq-cpu")) D.irq_cpu = atoi(v);
		else if (!strcmp(k, "--irq-max-runtime-us")) D.irq_max_runtime = (uint32_t)atoi(v);
		else if (!strcmp(k, "--hwmap")) D.hwmap = v;
		else if (!strcmp(k, "--thermal-dir")) D.thermal_dir = v;
		else if (!strcmp(k, "--thermal-max-c")) D.thermal_max_c = atof(v);
		else if (!strcmp(k, "--thermal-hyst-c")) D.thermal_hyst_c = atof(v);
		else if (!strcmp(k, "--cg")) D.cg = v;
		else if (!strcmp(k, "--prefix")) D.prefix = v;
		else if (!strcmp(k, "--sock")) D.sock = v;
		else if (!strcmp(k, "--status")) D.status = v;
		else return usage();
	}
	if (!cpus || parse_cpus(cpus) || D.limit <= 0 || D.limit > 1 || D.soft_limit <= 0 || D.soft_limit > D.limit) return usage();
	int e = zl_hwmap_load(D.hwmap, D.nodes, ZL_HW_MAX_NODES, &D.n_nodes);
	if (e) fprintf(stderr, "zl-admitd: %s nahi padha (%s): stream check mein har node anjaan\n", D.hwmap, strerror(-e));
	signal(SIGPIPE, SIG_IGN);
	struct sigaction sa = { .sa_handler = on_sig };
	sigaction(SIGTERM, &sa, NULL); sigaction(SIGINT, &sa, NULL);

	int lfd = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
	struct sockaddr_un a = { .sun_family = AF_UNIX };
	snprintf(a.sun_path, sizeof a.sun_path, "%s", D.sock);
	unlink(D.sock);
	if (lfd < 0 || bind(lfd, (struct sockaddr *)&a, sizeof a) || listen(lfd, 16)) { perror("zl-admitd: socket"); return 1; }
	chmod(D.sock, 0666);
	for (int i = 0; i < MAX_CLIENTS; i++) D.cl[i].fd = -1;
	fprintf(stderr, "zl-admitd: RT CPUs %s, limit %.2f (soft %.2f), %d hw nodes, apply %d, %s\n", cpus, D.limit, D.soft_limit, D.n_nodes, D.apply, D.sock);
	write_status();
	zl_service_ready();
	int wd = zl_service_watchdog_ms();
	while (!g_stop) {
		struct pollfd p[MAX_CLIENTS + 1]; int map[MAX_CLIENTS + 1], np = 0;
		p[np].fd = lfd; p[np].events = POLLIN; map[np++] = -1;
		for (int i = 0; i < MAX_CLIENTS; i++) if (D.cl[i].fd >= 0) { p[np].fd = D.cl[i].fd; p[np].events = POLLIN; map[np++] = i; }
		int r = poll(p, (nfds_t)np, wd && wd / 2 < 250 ? wd / 2 : 250);
		if (wd) zl_service_alive();
		{ static uint64_t next_th; struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts);
		  uint64_t now = (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
		  if (now >= next_th) { thermal_tick(); next_th = now + 500000000ull; } }
		if (r <= 0) continue;
		if (p[0].revents & POLLIN) {
			int cfd = accept4(lfd, NULL, NULL, SOCK_CLOEXEC | SOCK_NONBLOCK);
			if (cfd >= 0) {
				int s = -1; for (int i = 0; i < MAX_CLIENTS; i++) if (D.cl[i].fd < 0) { s = i; break; }
				struct ucred uc; socklen_t ul = sizeof uc;
				if (s < 0 || getsockopt(cfd, SOL_SOCKET, SO_PEERCRED, &uc, &ul)) close(cfd);
				else { D.cl[s].fd = cfd; D.cl[s].pid = uc.pid; D.cl[s].uid = uc.uid; }
			}
		}
		for (int j = 1; j < np; j++) {
			if (!p[j].revents) continue;
			int ci = map[j];
			char m[ZL_ADMIT_MSG];
			ssize_t n = recv(D.cl[ci].fd, m, sizeof m - 1, MSG_DONTWAIT);
			if (n <= 0) { if (n == 0 || (errno != EAGAIN && errno != EINTR)) drop(ci); continue; }
			m[n] = 0;
			handle(ci, m);
		}
	}
	for (int i = 0; i < MAX_CLIENTS; i++) if (D.cl[i].fd >= 0) drop(i);
	close(lfd); unlink(D.sock);
	if (D.status) unlink(D.status);
	fprintf(stderr, "zl-admitd: band (granted %llu, denied %llu)\n", (unsigned long long)D.granted, (unsigned long long)D.denied);
	return 0;
}
