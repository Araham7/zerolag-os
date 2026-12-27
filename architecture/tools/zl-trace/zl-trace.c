/* zl-trace: kernel ftrace record, .ztr + kernel ko Perfetto JSON mein, aur latency stats.
 *
 *   zl-trace record --out DIR [--secs S] [--cpus LIST]  kernel: sched_switch, sched_wakeup, irq entry/exit ->
 *                                                       DIR/kernel.txt (trace_clock mono = CLOCK_MONOTONIC)
 *   zl-trace export DIR -o trace.json                   DIR ki .ztr files + DIR/kernel.txt -> Chrome Trace Event JSON
 *                                                       (ui.perfetto.dev ya chrome://tracing mein kholo)
 *   zl-trace stats DIR                                  har BEGIN/END naam: count, p50/p99/max; instants; counters;
 *                                                       har zl-ring ka push -> pop latency (processes ke paar);
 *                                                       chhoote events; kernel: har CPU switches aur IRQs
 * Userspace events: process ko ZL_TRACE_DIR=DIR ke saath chalao (libzl-trace).
 */
#define _GNU_SOURCE
#include "zl_trace.h"
#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

/* ---------------- .ztr padhna ---------------- */
struct uev { uint64_t ts; int64_t v; uint32_t pid, tid; uint16_t id; uint8_t type; int file; };
struct tfile { uint32_t pid; char comm[17]; char *names[256]; int nn; struct { uint32_t tid; char name[17]; } th[64]; int nth; uint64_t dropped; };
static struct tfile F[64]; static int nF;
static struct uev *E; static size_t nE, capE;

static int load_ztr(const char *path)
{
	FILE *f = fopen(path, "rb"); if (!f) return -1;
	char mg[4]; uint32_t ver, pid; char comm[16];
	if (fread(mg, 1, 4, f) != 4 || memcmp(mg, ZL_TRACE_MAGIC, 4) || fread(&ver, 4, 1, f) != 1 || fread(&pid, 4, 1, f) != 1 || fread(comm, 1, 16, f) != 16 || nF >= 64) { fclose(f); return -1; }
	struct tfile *t = &F[nF]; memset(t, 0, sizeof *t); t->pid = pid; memcpy(t->comm, comm, 16);
	int c;
	while ((c = fgetc(f)) != EOF) {
		if (c == 'N') { uint16_t id, l; if (fread(&id, 2, 1, f) != 1 || fread(&l, 2, 1, f) != 1) break; char *s = calloc(1, l + 1u); if (fread(s, 1, l, f) != l) { free(s); break; } if (id < 256) { t->names[id] = s; if (id >= t->nn) t->nn = id + 1; } else free(s); }
		else if (c == 'T') { uint32_t tid; uint16_t l; char nm[17] = { 0 }; if (fread(&tid, 4, 1, f) != 1 || fread(&l, 2, 1, f) != 1) break; char tmp[256]; if (l > 255 || fread(tmp, 1, l, f) != l) break; memcpy(nm, tmp, l < 16 ? l : 16); if (t->nth < 64) { t->th[t->nth].tid = tid; memcpy(t->th[t->nth].name, nm, 17); t->nth++; } }
		else if (c == 'D') { uint32_t tid; uint64_t n; if (fread(&tid, 4, 1, f) != 1 || fread(&n, 8, 1, f) != 1) break; t->dropped += n; }
		else if (c == 'E') {
			uint8_t ty; uint16_t id; uint32_t tid; uint64_t ts; int64_t v;
			if (fread(&ty, 1, 1, f) != 1 || fread(&id, 2, 1, f) != 1 || fread(&tid, 4, 1, f) != 1 || fread(&ts, 8, 1, f) != 1 || fread(&v, 8, 1, f) != 1) break;
			if (nE == capE) { capE = capE ? capE * 2 : 65536; E = realloc(E, capE * sizeof *E); }
			E[nE++] = (struct uev){ ts, v, pid, tid, id, ty, nF };
		} else break;     /* kharab / adhoori file: jitna padha utna */
	}
	fclose(f);
	nF++;
	return 0;
}

static void load_dir(const char *dir)
{
	DIR *d = opendir(dir); if (!d) return;
	struct dirent *e;
	while ((e = readdir(d))) {
		size_t l = strlen(e->d_name);
		if (l > 4 && !strcmp(e->d_name + l - 4, ".ztr")) { char p[1024]; snprintf(p, sizeof p, "%s/%s", dir, e->d_name); load_ztr(p); }
	}
	closedir(d);
}
static const char *ename(const struct uev *e) { const char *s = e->id < 256 ? F[e->file].names[e->id] : NULL; return s ? s : "?"; }

/* ---------------- kernel.txt padhna ---------------- */
struct kev { uint64_t ts; int cpu; int kind; /* 1 switch, 2 irq in, 3 irq out, 4 wakeup */ int irq, pid; char comm[24]; };
static struct kev *K; static size_t nK, capK;

static void load_kernel(const char *path)
{
	FILE *f = fopen(path, "re"); if (!f) return;
	char l[1024];
	while (fgets(l, sizeof l, f)) {
		if (l[0] == '#') continue;
		char *br = strchr(l, '['); if (!br) continue;
		int cpu = atoi(br + 1);
		char *ev = NULL; double ts = 0;
		/* "... [002] d..2.  123.456789: sched_switch: ..." */
		char *p = strchr(br, ']'); if (!p) continue;
		for (char *q = p + 1; *q; q++) if (*q == ':' && q > p + 2) {
			char *s = q - 1; while (s > p && ((*s >= '0' && *s <= '9') || *s == '.')) s--;
			ts = atof(s + 1); ev = q + 2; break;
		}
		if (!ev) continue;
		struct kev k = { .ts = (uint64_t)(ts * 1e9 + 0.5), .cpu = cpu, .pid = -1 };
		char *a;
		if (!strncmp(ev, "sched_switch:", 13) && (a = strstr(ev, "next_comm="))) {
			k.kind = 1; sscanf(a, "next_comm=%23s", k.comm);
			char *np = strstr(a, "next_pid="); if (np) k.pid = atoi(np + 9);
			/* comm mein space ho sakta hai: next_pid se pehle tak lo */
			char *e2 = strstr(a, " next_pid="); if (e2) { size_t n = (size_t)(e2 - (a + 10)); if (n > 23) n = 23; memcpy(k.comm, a + 10, n); k.comm[n] = 0; }
		} else if (!strncmp(ev, "irq_handler_entry:", 18) && (a = strstr(ev, "irq="))) {
			k.kind = 2; k.irq = atoi(a + 4); char *nm = strstr(a, "name="); if (nm) sscanf(nm + 5, "%23s", k.comm);
		} else if (!strncmp(ev, "irq_handler_exit:", 17) && (a = strstr(ev, "irq="))) { k.kind = 3; k.irq = atoi(a + 4); }
		else if (!strncmp(ev, "sched_wakeup:", 13) && (a = strstr(ev, "pid="))) { k.kind = 4; k.pid = atoi(a + 4); char *c = strstr(ev, "comm="); if (c) sscanf(c + 5, "%23s", k.comm); }
		else continue;
		if (nK == capK) { capK = capK ? capK * 2 : 65536; K = realloc(K, capK * sizeof *K); }
		K[nK++] = k;
	}
	fclose(f);
}

static int cmp_u64(const void *a, const void *b) { uint64_t x = *(const uint64_t *)a, y = *(const uint64_t *)b; return x < y ? -1 : x > y; }
static int cmp_ev(const void *a, const void *b) { const struct uev *x = a, *y = b; return x->ts < y->ts ? -1 : x->ts > y->ts; }
static void jstr(FILE *o, const char *s) { fputc('"', o); for (; *s; s++) { if (*s == '"' || *s == '\\') fputc('\\', o); if ((unsigned char)*s >= 0x20) fputc(*s, o); } fputc('"', o); }

/* ring flow id: naam + seq (push aur pop alag processes mein, dono ke paas yahi do cheezein) */
static uint64_t fnv(const char *s) { uint64_t h = 1469598103934665603ull; for (; *s; s++) { h ^= (unsigned char)*s; h *= 1099511628211ull; } return h; }
static uint64_t flow_id(const char *name, int64_t seq) { return fnv(name) ^ ((uint64_t)(uint32_t)seq * 0x9E3779B97F4A7C15ull); }

static int cmd_export(const char *dir, const char *outp)
{
	load_dir(dir);
	char kp[1024]; snprintf(kp, sizeof kp, "%s/kernel.txt", dir); load_kernel(kp);
	FILE *o = fopen(outp, "w"); if (!o) { perror(outp); return 1; }
	fprintf(o, "{\"displayTimeUnit\":\"ns\",\"traceEvents\":[\n");
	int first = 1;
#define SEP() do { if (!first) fputs(",\n", o); first = 0; } while (0)
	for (int i = 0; i < nF; i++) {
		SEP(); fprintf(o, "{\"ph\":\"M\",\"name\":\"process_name\",\"pid\":%u,\"args\":{\"name\":", F[i].pid); jstr(o, F[i].comm); fputs("}}", o);
		for (int k = 0; k < F[i].nth; k++) { SEP(); fprintf(o, "{\"ph\":\"M\",\"name\":\"thread_name\",\"pid\":%u,\"tid\":%u,\"args\":{\"name\":", F[i].pid, F[i].th[k].tid); jstr(o, F[i].th[k].name); fputs("}}", o); }
	}
	qsort(E, nE, sizeof *E, cmp_ev);
	for (size_t i = 0; i < nE; i++) {
		const struct uev *e = &E[i]; SEP();
		if (e->type == ZL_TR_RING_PUSH || e->type == ZL_TR_RING_POP) {      /* chhota slice + teer (flow) */
			const char *rn = ename(e), *bare = !strncmp(rn, "ring ", 5) ? rn + 5 : rn;
			int push = e->type == ZL_TR_RING_PUSH;
			fprintf(o, "{\"ph\":\"X\",\"pid\":%u,\"tid\":%u,\"ts\":%.3f,\"dur\":1,\"cat\":\"zl-ring\",\"name\":\"%s ", e->pid, e->tid, e->ts / 1e3, push ? "push" : "pop");
			for (const char *c = bare; *c; c++) if (*c != '"' && *c != '\\' && (unsigned char)*c >= 0x20) fputc(*c, o);
			fprintf(o, "\",\"args\":{\"seq\":%lld}}", (long long)e->v);
			SEP(); fprintf(o, "{\"ph\":\"%s\",%s\"pid\":%u,\"tid\":%u,\"ts\":%.3f,\"cat\":\"zl-ring\",\"id\":\"%016llx\",\"name\":", push ? "s" : "f",
			               push ? "" : "\"bp\":\"e\",", e->pid, e->tid, e->ts / 1e3 + (push ? 0.0 : 0.0005), (unsigned long long)flow_id(rn, e->v));
			jstr(o, bare); fputc('}', o);
			continue;
		}
		const char *ph = e->type == ZL_TR_BEGIN ? "B" : e->type == ZL_TR_END ? "E" : e->type == ZL_TR_INSTANT ? "i" : "C";
		fprintf(o, "{\"ph\":\"%s\",\"pid\":%u,\"tid\":%u,\"ts\":%.3f,\"name\":", ph, e->pid, e->tid, e->ts / 1e3); jstr(o, ename(e));
		if (e->type == ZL_TR_INSTANT) fputs(",\"s\":\"t\"", o);
		if (e->type == ZL_TR_COUNTER) fprintf(o, ",\"args\":{\"value\":%lld}", (long long)e->v);
		fputc('}', o);
	}
	/* kernel: har CPU ek track (pid 0), scheduler slices "X", IRQs alag track */
	if (nK) {
		SEP(); fputs("{\"ph\":\"M\",\"name\":\"process_name\",\"pid\":0,\"args\":{\"name\":\"kernel (CPUs)\"}}", o);
		int maxcpu = 0; for (size_t i = 0; i < nK; i++) if (K[i].cpu > maxcpu) maxcpu = K[i].cpu;
		for (int c = 0; c <= maxcpu && c < 64; c++) {
			SEP(); fprintf(o, "{\"ph\":\"M\",\"name\":\"thread_name\",\"pid\":0,\"tid\":%d,\"args\":{\"name\":\"CPU %d\"}}", 1000 + c, c);
			SEP(); fprintf(o, "{\"ph\":\"M\",\"name\":\"thread_name\",\"pid\":0,\"tid\":%d,\"args\":{\"name\":\"CPU %d irq\"}}", 2000 + c, c);
		}
		uint64_t start[64] = { 0 }; char cur[64][24]; memset(cur, 0, sizeof cur);
		for (size_t i = 0; i < nK; i++) {
			struct kev *k = &K[i]; int c = k->cpu & 63;
			if (k->kind == 1) {
				if (start[c] && cur[c][0] && strncmp(cur[c], "swapper", 7)) {
					SEP(); fprintf(o, "{\"ph\":\"X\",\"pid\":0,\"tid\":%d,\"ts\":%.3f,\"dur\":%.3f,\"name\":", 1000 + c, start[c] / 1e3, (k->ts - start[c]) / 1e3); jstr(o, cur[c]); fputc('}', o);
				}
				start[c] = k->ts; snprintf(cur[c], sizeof cur[c], "%s", k->comm);
			} else if (k->kind == 2 || k->kind == 3) {
				SEP(); fprintf(o, "{\"ph\":\"%s\",\"pid\":0,\"tid\":%d,\"ts\":%.3f,\"name\":\"irq %d %s\"}", k->kind == 2 ? "B" : "E", 2000 + c, k->ts / 1e3, k->irq, k->kind == 2 ? k->comm : "");
			}
		}
	}
	fputs("\n]}\n", o);
	fclose(o);
	printf("zl-trace: %d processes, %zu user events, %zu kernel events -> %s\n", nF, nE, nK, outp);
	return 0;
}

struct pk { uint64_t key, ts; const char *name; };
static int cmp_pk(const void *a, const void *b) { uint64_t x = ((const struct pk *)a)->key, y = ((const struct pk *)b)->key; return x < y ? -1 : x > y; }

static int cmd_stats(const char *dir)
{
	load_dir(dir);
	char kp[1024]; snprintf(kp, sizeof kp, "%s/kernel.txt", dir); load_kernel(kp);
	qsort(E, nE, sizeof *E, cmp_ev);
	printf("%-14s %-16s %8s %10s %10s %10s\n", "PROCESS", "NAAM", "COUNT", "P50_US", "P99_US", "MAX_US");
	/* har (file, naam) ke liye */
	uint64_t *dur = malloc(nE * sizeof *dur + 8);
	for (int fi = 0; fi < nF; fi++) for (int id = 0; id < F[fi].nn; id++) {
		size_t nd = 0, ni = 0, nc = 0; int64_t cmin = 0, cmax = 0, clast = 0;
		uint64_t open_ts[64]; uint32_t open_tid[64]; int no = 0;
		for (size_t i = 0; i < nE; i++) {
			const struct uev *e = &E[i]; if (e->file != fi || e->id != id) continue;
			if (e->type == ZL_TR_BEGIN && no < 64) { open_ts[no] = e->ts; open_tid[no] = e->tid; no++; }
			else if (e->type == ZL_TR_END) { for (int k = no - 1; k >= 0; k--) if (open_tid[k] == e->tid) { dur[nd++] = e->ts - open_ts[k]; open_ts[k] = open_ts[no - 1]; open_tid[k] = open_tid[no - 1]; no--; break; } }
			else if (e->type == ZL_TR_INSTANT) ni++;
			else if (e->type == ZL_TR_RING_PUSH || e->type == ZL_TR_RING_POP) continue;   /* neeche alag */
			else { if (!nc || e->v < cmin) cmin = e->v; if (!nc || e->v > cmax) cmax = e->v; clast = e->v; nc++; }
		}
		const char *nm = F[fi].names[id] ? F[fi].names[id] : "?";
		if (nd) { qsort(dur, nd, 8, cmp_u64); printf("%-14s %-16s %8zu %10.1f %10.1f %10.1f\n", F[fi].comm, nm, nd, dur[nd / 2] / 1e3, dur[nd * 99 / 100] / 1e3, dur[nd - 1] / 1e3); }
		if (ni) printf("%-14s %-16s %8zu  (instant)\n", F[fi].comm, nm, ni);
		if (nc) printf("%-14s %-16s %8zu  (counter: min %lld, max %lld, aakhri %lld)\n", F[fi].comm, nm, nc, (long long)cmin, (long long)cmax, (long long)clast);
	}
	free(dur);
	/* zl-ring: har push ka (naam, seq) -> ts; har pop ko usse milao (kisi bhi process mein) */
	struct pk *P = malloc(nE * sizeof *P + 8);
	size_t np = 0;
	for (size_t i = 0; i < nE; i++) if (E[i].type == ZL_TR_RING_PUSH) P[np++] = (struct pk){ flow_id(ename(&E[i]), E[i].v), E[i].ts, ename(&E[i]) };
	qsort(P, np, sizeof *P, cmp_pk);
	const char *rn[64]; size_t rpush[64] = { 0 }, rpop[64] = { 0 }, rmiss[64] = { 0 }, rlatn[64] = { 0 }; uint64_t *rlat[64]; int nr = 0;
	for (size_t i = 0; i < np; i++) {
		int r = -1; for (int k = 0; k < nr; k++) if (!strcmp(rn[k], P[i].name)) r = k;
		if (r < 0 && nr < 64) { r = nr++; rn[r] = P[i].name; rlat[r] = malloc(nE * sizeof(uint64_t) + 8); }
		if (r >= 0) rpush[r]++;
	}
	for (size_t i = 0; i < nE; i++) {
		if (E[i].type != ZL_TR_RING_POP) continue;
		const char *nm = ename(&E[i]); uint64_t key = flow_id(nm, E[i].v);
		int r = -1; for (int k = 0; k < nr; k++) if (!strcmp(rn[k], nm)) r = k;
		if (r < 0 && nr < 64) { r = nr++; rn[r] = nm; rlat[r] = malloc(nE * sizeof(uint64_t) + 8); }   /* sirf pops: likhne wale ka trace band */
		if (r < 0) continue;
		rpop[r]++;
		size_t lo = 0, hi = np;                      /* sabse naya push jo pop se pehle tha */
		while (lo < hi) { size_t m = (lo + hi) / 2; if (P[m].key < key) lo = m + 1; else hi = m; }
		uint64_t best = 0; int found = 0;
		for (size_t m = lo; m < np && P[m].key == key; m++) if (P[m].ts <= E[i].ts && (!found || P[m].ts > best)) { best = P[m].ts; found = 1; }
		if (found) rlat[r][rlatn[r]++] = E[i].ts - best; else rmiss[r]++;
	}
	if (nr) printf("%-30s %8s %8s %10s %10s %10s\n", "RING (push -> pop)", "PUSH", "POP", "P50_US", "P99_US", "MAX_US");
	for (int r = 0; r < nr; r++) {
		size_t n = rlatn[r];
		if (n) qsort(rlat[r], n, 8, cmp_u64);
		printf("%-30s %8zu %8zu %10.1f %10.1f %10.1f%s\n", rn[r] + (strncmp(rn[r], "ring ", 5) ? 0 : 5), rpush[r], rpop[r],
		       n ? rlat[r][n / 2] / 1e3 : 0, n ? rlat[r][n * 99 / 100] / 1e3 : 0, n ? rlat[r][n - 1] / 1e3 : 0, !rpush[r] ? "  (push nahi mila: likhne wale ka trace band)" : rpop[r] ? "" : "  (pop nahi mila: kisi ne nahi padha, ya padhne wale ka trace band)");
		free(rlat[r]);
	}
	free(P);
	for (int fi = 0; fi < nF; fi++) if (F[fi].dropped) printf("!! %s[%u]: %llu events chhoote (ring bhara)\n", F[fi].comm, F[fi].pid, (unsigned long long)F[fi].dropped);
	if (nK) {
		int sw[64] = { 0 }, irq[64] = { 0 }, maxc = 0;
		for (size_t i = 0; i < nK; i++) { int c = K[i].cpu & 63; if (c > maxc) maxc = c; if (K[i].kind == 1) sw[c]++; else if (K[i].kind == 2) irq[c]++; }
		printf("kernel: %zu events\n", nK);
		for (int c = 0; c <= maxc; c++) printf("  CPU %d: %d context switches, %d IRQs\n", c, sw[c], irq[c]);
	}
	return 0;
}

static int wr(const char *base, const char *f, const char *v)
{
	char p[512]; snprintf(p, sizeof p, "%s/%s", base, f);
	FILE *fp = fopen(p, "we"); if (!fp) return -errno;
	int r = fputs(v, fp) < 0 ? -EIO : 0; if (fclose(fp)) r = -errno; return r;
}

static int cmd_record(const char *dir, double secs, const char *cpus)
{
	const char *base = !access("/sys/kernel/tracing/trace", F_OK) ? "/sys/kernel/tracing" : !access("/sys/kernel/debug/tracing/trace", F_OK) ? "/sys/kernel/debug/tracing" : NULL;
	if (!base) { fprintf(stderr, "zl-trace: tracefs nahi mila (mount -t tracefs nodev /sys/kernel/tracing; root?)\n"); return 1; }
	static const char *evs[] = { "sched/sched_switch", "sched/sched_wakeup", "irq/irq_handler_entry", "irq/irq_handler_exit" };
	wr(base, "tracing_on", "0");
	if (wr(base, "trace_clock", "mono")) fprintf(stderr, "zl-trace: trace_clock mono nahi laga: timeline milegi nahi\n");
	wr(base, "buffer_size_kb", "4096");
	wr(base, "trace", "");
	if (cpus) {   /* "2-3" ya "2,3" -> hex mask */
		unsigned long m = 0; char b[64]; snprintf(b, sizeof b, "%s", cpus);
		for (char *t = strtok(b, ","); t; t = strtok(NULL, ",")) { int a, z; if (sscanf(t, "%d-%d", &a, &z) != 2) a = z = atoi(t); for (int c = a; c <= z; c++) m |= 1ul << c; }
		char h[32]; snprintf(h, sizeof h, "%lx", m); wr(base, "tracing_cpumask", h);
	}
	for (size_t i = 0; i < sizeof evs / sizeof evs[0]; i++) { char f[128]; snprintf(f, sizeof f, "events/%s/enable", evs[i]); if (wr(base, f, "1")) fprintf(stderr, "zl-trace: %s nahi\n", evs[i]); }
	wr(base, "tracing_on", "1");
	struct timespec ts = { (time_t)secs, (long)((secs - (long)secs) * 1e9) }; nanosleep(&ts, NULL);
	wr(base, "tracing_on", "0");
	char src[512], dst[1024]; snprintf(src, sizeof src, "%s/trace", base); snprintf(dst, sizeof dst, "%s/kernel.txt", dir);
	FILE *in = fopen(src, "re"), *o = fopen(dst, "w");
	size_t n = 0; char b[65536]; size_t r;
	if (in && o) while ((r = fread(b, 1, sizeof b, in)) > 0) { fwrite(b, 1, r, o); n += r; }
	if (in) fclose(in);
	if (o) fclose(o);
	for (size_t i = 0; i < sizeof evs / sizeof evs[0]; i++) { char f[128]; snprintf(f, sizeof f, "events/%s/enable", evs[i]); wr(base, f, "0"); }
	if (cpus) wr(base, "tracing_cpumask", "ffffffff");
	wr(base, "trace", "");
	printf("zl-trace: %.1f s kernel trace (%s) -> %s (%zu KB)\n", secs, base, dst, n / 1024);
	return o ? 0 : 1;
}

#ifndef ZL_TRACE_NO_MAIN
int main(int argc, char **argv)
{
	if (argc >= 3 && !strcmp(argv[1], "export")) { const char *out = "trace.json"; for (int i = 3; i + 1 < argc; i++) if (!strcmp(argv[i], "-o")) out = argv[i + 1]; return cmd_export(argv[2], out); }
	if (argc >= 3 && !strcmp(argv[1], "stats")) return cmd_stats(argv[2]);
	if (argc >= 2 && !strcmp(argv[1], "record")) {
		const char *dir = NULL, *cpus = NULL; double secs = 3;
		for (int i = 2; i + 1 < argc; i += 2) { if (!strcmp(argv[i], "--out")) dir = argv[i + 1]; else if (!strcmp(argv[i], "--secs")) secs = atof(argv[i + 1]); else if (!strcmp(argv[i], "--cpus")) cpus = argv[i + 1]; }
		if (dir) { mkdir(dir, 0755); return cmd_record(dir, secs, cpus); }
	}
	fprintf(stderr, "zl-trace record --out DIR [--secs S] [--cpus LIST]\nzl-trace export DIR [-o trace.json]\nzl-trace stats DIR\n");
	return 2;
}
#endif
