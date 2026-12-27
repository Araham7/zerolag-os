/* zl-gpio-test: zl-hwd ka gpiod backend, kernel ki nakli GPIO chip (gpio-sim, configfs) pe.
 * Test kernel (config/zl-test.config, CONFIG_GPIO_SIM) chahiye: QEMU mein "zl.test=gpio".
 * PC pe gpio-sim na ho to sirf hwmap wala test chalta hai, baaki SKIP ("require" do to FAIL).
 * Root chahiye (configfs, setuid). Exit code = FAIL ki ginti.
 */
#define _GNU_SOURCE
#include "zl_hw.h"
#include "zl_ring_hot.h"
#include "zl_ring_ctl.h"
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

static const char *HW = "/tmp/zl-gt.sock", *SET = "/tmp/zl-gt-set.sock", *NODES = "/tmp/zl-gt.nodes", *MAP = "/tmp/zl-gt.toml";
static const char *CFS = "/sys/kernel/config/gpio-sim/zl-gt";
static int fails; static pid_t hwd;
static char sim[200];   /* /sys/devices/platform/gpio-sim.N/gpiochipM */

#define CHECK(c, ...) do { if (!(c)) { printf("    FAIL: " __VA_ARGS__); printf("  (line %d)\n", __LINE__); return 1; } } while (0)
static void result(const char *name, int bad) { printf("%s %s\n", bad ? "FAIL" : "PASS", name); fails += bad; fflush(stdout); }
static void msleep(int ms) { struct timespec ts = { ms / 1000, (long)(ms % 1000) * 1000000L }; nanosleep(&ts, NULL); }
static int wr(const char *p, const char *v) { int fd = open(p, O_WRONLY); if (fd < 0) return -errno; int r = write(fd, v, strlen(v)) < 0 ? -errno : 0; close(fd); return r; }
static int rd_all(const char *p, char *o, size_t cap) { int fd = open(p, O_RDONLY); if (fd < 0) return -errno; ssize_t n = read(fd, o, cap - 1); close(fd); if (n < 0) return -1; o[n] = 0; return 0; }
static int rd(const char *p, char *o, size_t cap) { int e = rd_all(p, o, cap); if (e) return e; char *nl = strchr(o, '\n'); if (nl) *nl = 0; return 0; }
static int pull(int line, int up) { char p[300]; snprintf(p, sizeof p, "%s/sim_gpio%d/pull", sim, line); return wr(p, up ? "pull-up" : "pull-down"); }
static int simval(int line) { char p[300], v[8]; snprintf(p, sizeof p, "%s/sim_gpio%d/value", sim, line); return rd(p, v, sizeof v) ? -1 : atoi(v); }

static const char *MAPTEXT =
	"[node.\"/hw/key/power\"]\nsubsystem = \"gpiod\"\nchip = \"zl-sim\"\nline = 0\nformat = \"gpio\"\nunit = \"level\"\n"
	"[node.\"/hw/key/vol_up\"]\nsubsystem = \"gpiod\"\nchip = \"zl-sim\"\nline = 1\nformat = \"gpio\"\nunit = \"level\"\nactive_low = true\n"
	"[node.\"/hw/led/0\"]\nsubsystem = \"gpiod\"\nchip = \"zl-sim\"\nline = 4\nformat = \"gpio\"\nunit = \"level\"\ndirection = \"output\"\nvalue = 0\nset_uids = \"4242\"\n"
	"[node.\"/hw/key/nahi\"]\nsubsystem = \"gpiod\"\nchip = \"koi-chip-nahi\"\nline = 0\nformat = \"gpio\"\n"
	"[node.\"/hw/key/door\"]\nsubsystem = \"gpiod\"\nchip = \"zl-sim\"\nline = 99\nformat = \"gpio\"\n";

/* ---- 1: hwmap ke gpiod keys (PC pe bhi) ---- */
static int t_map(void)
{
	struct zl_hw_node_cfg n[8]; int cnt, errs;
	const char *bad =
		"[node.\"/hw/a\"]\nsubsystem = \"gpiod\"\nline = 0\nformat = \"gpio\"\n"                           /* chip nahi */
		"[node.\"/hw/b\"]\nsubsystem = \"gpiod\"\nchip = \"x\"\nformat = \"f32\"\n"                        /* format gpio nahi */
		"[node.\"/hw/c\"]\nsubsystem = \"gpiod\"\nchip = \"x\"\nformat = \"gpio\"\nedge = \"kabhi\"\n"   /* galat edge */
		"[node.\"/hw/d\"]\nsignal = \"const\"\nformat = \"gpio\"\nrate_hz_max = 10\n";                     /* sim + gpio */
	int save = dup(2), dn = open("/dev/null", O_WRONLY); dup2(dn, 2); close(dn);
	zl_hwmap_parse(bad, n, 8, &cnt, &errs);
	dup2(save, 2); close(save);
	CHECK(cnt == 0 && errs == 4, "galat gpiod nodes: %d sahi, %d galti (0, 4 chahiye)\n", cnt, errs);
	CHECK(zl_hwmap_parse(MAPTEXT, n, 8, &cnt, &errs) == 0 && cnt == 5 && errs == 0, "test map %d\n", cnt);
	CHECK(n[1].active_low && n[2].output && !strcmp(n[2].set_uids, "4242") && n[0].edge == 3 && n[0].rate_hz_max == 1000 && n[0].slots == 1024,
	      "defaults/keys\n");
	printf("    4 galat gpiod nodes pakde; test map ke 5 nodes, edge default dono, rate 1000 events/s, 1024 slots\n");
	return 0;
}

static int sim_setup(void)
{
	if (access("/sys/kernel/config", F_OK)) return -ENOENT;
	if (access("/sys/kernel/config/gpio-sim", F_OK)) mount("none", "/sys/kernel/config", "configfs", 0, NULL);
	if (access("/sys/kernel/config/gpio-sim", F_OK)) return -ENOENT;
	char p[300], dev[64], chip[64];
	mkdir(CFS, 0755);
	snprintf(p, sizeof p, "%s/bank0", CFS); mkdir(p, 0755);
	snprintf(p, sizeof p, "%s/bank0/num_lines", CFS); if (wr(p, "8")) return -EIO;
	snprintf(p, sizeof p, "%s/bank0/label", CFS); wr(p, "zl-sim");
	snprintf(p, sizeof p, "%s/live", CFS); if (wr(p, "1")) return -EIO;
	snprintf(p, sizeof p, "%s/dev_name", CFS); if (rd(p, dev, sizeof dev)) return -EIO;
	snprintf(p, sizeof p, "%s/bank0/chip_name", CFS); if (rd(p, chip, sizeof chip)) return -EIO;
	snprintf(sim, sizeof sim, "/sys/devices/platform/%s/%s", dev, chip);
	printf("    gpio-sim: %s (label zl-sim, 8 lines)\n", sim);
	return 0;
}
static void sim_teardown(void)
{
	char p[300];
	snprintf(p, sizeof p, "%s/live", CFS); wr(p, "0");
	snprintf(p, sizeof p, "%s/bank0", CFS); rmdir(p);
	rmdir(CFS);
}

static pid_t start_hwd(void)
{
	unlink(NODES);
	pid_t p = fork();
	if (!p) {
		char *av[] = { "zl-hwd", "--map", (char *)MAP, "--sock", (char *)HW, "--set-sock", (char *)SET, "--nodes", (char *)NODES,
		               "--cap-verify-sock", "/tmp/zl-gt-nahi.sock", "--no-mlock", NULL };
		_exit(zl_hwd_main(12, av));
	}
	for (int i = 0; i < 300 && access(NODES, F_OK); i++) msleep(10);
	return p;
}
static int stop(pid_t *p, int sig) { if (!*p) return -1; kill(*p, sig); int st; waitpid(*p, &st, 0); *p = 0; return WIFEXITED(st) ? WEXITSTATUS(st) : -1; }

struct app { struct zl_ring_client *c; struct zl_ring_reader *rd; struct zl_stream_info in; };
static int app_open(struct app *a, const char *node)
{
	char why[160];
	if (zl_ring_client_connect(HW, "zl-gpio-test", 1000, &a->c)) return -1;
	struct zl_open_opts o = { .cap_token_fd = -1, .expect_schema = zl_hw_schema_hash(ZL_FMT_GPIO, "level") };
	int e = zl_ring_client_open(a->c, node, &o, &a->rd, &a->in, why, sizeof why);
	if (e) { printf("    open %s: %s %s\n", node, strerror(-e), why); zl_ring_client_destroy(a->c); a->c = NULL; }
	return e;
}
static void app_close(struct app *a) { if (!a->c) return; zl_ring_client_close_stream(a->c, a->in.stream_id, a->rd); zl_ring_client_destroy(a->c); a->c = NULL; }
/* agla sample, ms tak ruko */
static int next(struct app *a, struct zl_sample_hdr *h, struct zl_hw_gpio *g, int ms)
{
	uint64_t end = zl_now_ns() + (uint64_t)ms * 1000000ull;
	for (;;) {
		int l = zl_ring_pop(a->rd, h, g, sizeof *g);
		if (l == (int)sizeof *g) return 0;
		if (l != -EAGAIN || zl_now_ns() >= end) return -1;
		zl_ring_wait(a->rd, end);
	}
}
static int nodes_has(const char *s) { char b[4096]; return !rd_all(NODES, b, sizeof b) && strstr(b, s); }

/* ---- 2: nodes ---- */
static int t_nodes(void)
{
	char b[4096] = ""; rd_all(NODES, b, sizeof b);
	int n = 0; for (char *p = b; (p = strstr(p, "\n  gpio ")); p++) n++;
	printf("    gpio nodes chale: %d (koi-chip-nahi aur line 99 chhode)\n", n);
	CHECK(n == 3 && nodes_has("/hw/led/0") && !nodes_has("/hw/key/nahi") && !nodes_has("/hw/key/door"), "nodes\n");
	return 0;
}

/* ---- 3: input: shuru ki halat, phir 200 edges ---- */
static int cmp_u64(const void *a, const void *b) { uint64_t x = *(const uint64_t *)a, y = *(const uint64_t *)b; return x < y ? -1 : x > y; }
static int t_input(void)
{
	struct app a; CHECK(app_open(&a, "/hw/key/power") == 0, "open\n");
	struct zl_sample_hdr h; struct zl_hw_gpio g;
	int l = zl_ring_read_last(a.rd, &h, &g, sizeof g);
	CHECK(l == (int)sizeof g && g.edge == ZL_GPIO_STATE && g.value == 0, "shuru ki halat (latest) %d %u %u\n", l, g.value, g.edge);
	enum { N = 200 }; static uint64_t lat[N]; int bad = 0, got = 0; uint64_t last_ts = 0; uint32_t last_seq = 0;
	for (int i = 0; i < N; i++) {
		int up = !(i & 1);
		pull(0, up);
		if (next(&a, &h, &g, 1000)) break;
		uint64_t now = zl_now_ns();
		lat[got++] = now > h.ts_ns ? now - h.ts_ns : 0;
		if (g.value != (uint32_t)up || g.edge != (up ? ZL_GPIO_RISING : ZL_GPIO_FALLING) || (last_seq && g.line_seqno != last_seq + 1) || h.ts_ns <= last_ts) bad++;
		last_seq = g.line_seqno; last_ts = h.ts_ns;
		msleep(1);
	}
	app_close(&a);
	qsort(lat, (size_t)got, sizeof lat[0], cmp_u64);
	printf("    %d edges mein %d mile, %d galat (value/edge/seqno/ts), dropped %u; kernel IRQ pal -> app: p50 %.1f us, p99 %.1f us, max %.1f us\n",
	       N, got, bad, g.dropped, got ? lat[got / 2] / 1e3 : 0, got ? lat[got * 99 / 100] / 1e3 : 0, got ? lat[got - 1] / 1e3 : 0);
	CHECK(got == N && bad == 0 && g.dropped == 0, "edges\n");
	msleep(1100);
	CHECK(nodes_has("events 201") || nodes_has("events 200"), "halat file mein events\n");
	return 0;
}

/* ---- 4: active_low ---- */
static int t_active_low(void)
{
	struct app a; CHECK(app_open(&a, "/hw/key/vol_up") == 0, "open\n");
	struct zl_sample_hdr h; struct zl_hw_gpio g;
	int l = zl_ring_read_last(a.rd, &h, &g, sizeof g);
	uint32_t v0 = g.value;
	pull(1, 1);
	int ok = l == (int)sizeof g && !next(&a, &h, &g, 1000);
	printf("    active_low: physical 0 pe value %u; pull-up pe value %u (%s)\n", v0, g.value, g.edge == ZL_GPIO_FALLING ? "falling" : "?");
	pull(1, 0); app_close(&a);
	CHECK(ok && v0 == 1 && g.value == 0 && g.edge == ZL_GPIO_FALLING, "active_low\n");
	return 0;
}

/* ---- 5: output: SET, sim pe value, ring pe halat ---- */
static int t_output(void)
{
	struct app a; CHECK(app_open(&a, "/hw/led/0") == 0, "open\n");
	struct zl_sample_hdr h; struct zl_hw_gpio g; char why[160];
	int l = zl_ring_read_last(a.rd, &h, &g, sizeof g), v0 = g.value, s0 = simval(4);
	int e1 = zl_hw_set(SET, "/hw/led/0", 1, why, sizeof why);
	int got = !next(&a, &h, &g, 1000); int s1 = simval(4); uint32_t r1 = g.value;
	int e0 = zl_hw_set(SET, "/hw/led/0", 0, why, sizeof why);
	int got0 = !next(&a, &h, &g, 1000); int s2 = simval(4);
	app_close(&a);
	printf("    led: shuru %d (sim %d); SET 1 -> %s, sim %d, ring %u; SET 0 -> sim %d, ring %u\n", v0, s0, e1 ? strerror(-e1) : "OK", s1, r1, s2, g.value);
	CHECK(l == (int)sizeof g && v0 == 0 && s0 == 0 && !e1 && got && s1 == 1 && r1 == 1 && !e0 && got0 && s2 == 0 && g.value == 0, "output\n");
	return 0;
}

/* ---- 6: ijazat: set_uids, input pe SET, anjaan node ---- */
static int set_as(uid_t u, const char *node)
{
	pid_t p = fork();
	if (!p) { if (setuid(u)) _exit(99); char w[160]; int e = zl_hw_set(SET, node, 1, w, sizeof w); _exit(e == 0 ? 0 : e == -EPERM ? 1 : e == -EINVAL ? 2 : e == -ENOENT ? 3 : 4); }
	int st; waitpid(p, &st, 0); return WIFEXITED(st) ? WEXITSTATUS(st) : -1;
}
static int t_perm(void)
{
	int other = set_as(5555, "/hw/led/0"), allowed = set_as(4242, "/hw/led/0"), in = set_as(0, "/hw/key/power"), none = set_as(0, "/hw/nahi");
	char why[160]; zl_hw_set(SET, "/hw/led/0", 0, why, sizeof why);
	printf("    uid 5555: %s; uid 4242: %s; input pe SET: %s; anjaan node: %s\n", other == 1 ? "mana" : "?", allowed == 0 ? "OK" : "?",
	       in == 2 ? "mana (not_output)" : "?", none == 3 ? "mana (no_node)" : "?");
	CHECK(other == 1 && allowed == 0 && in == 2 && none == 3, "ijazat %d %d %d %d\n", other, allowed, in, none);
	return 0;
}

/* ---- 7: zl-hwd kill -9: kernel line chhod deta hai, naya zl-hwd wahi lines le leta ---- */
static int t_crash(void)
{
	stop(&hwd, SIGKILL);
	hwd = start_hwd();
	msleep(300);
	struct app a; int e = app_open(&a, "/hw/key/power");
	struct zl_sample_hdr h; struct zl_hw_gpio g; int ok = 0;
	if (!e) { pull(0, 1); ok = !next(&a, &h, &g, 1000) && g.value == 1; pull(0, 0); app_close(&a); }
	char b[4096] = ""; rd_all(NODES, b, sizeof b); int n = 0; for (char *p = b; (p = strstr(p, "\n  gpio ")); p++) n++;
	printf("    kill -9 ke baad naya zl-hwd: %d gpio nodes, edge %s\n", n, ok ? "mila" : "nahi mila");
	CHECK(n == 3 && ok, "crash\n");
	return 0;
}

static int t_term(void)
{
	int ex = stop(&hwd, SIGTERM);
	printf("    SIGTERM: exit %d, set socket %s\n", ex, access(SET, F_OK) ? "hata" : "bacha");
	CHECK(ex == 0 && access(SET, F_OK), "term\n");
	return 0;
}

int main(int argc, char **argv)
{
	setvbuf(stdout, NULL, _IOLBF, 0);
	signal(SIGPIPE, SIG_IGN);
	int require = argc > 1 && !strcmp(argv[1], "require");
	result("1 hwmap: gpiod keys aur galtiyan", t_map());
	int e = geteuid() ? -EPERM : sim_setup();
	if (e) {
		printf("SKIP 2-8: gpio-sim nahi (%s): test kernel (config/zl-test.config) aur root chahiye\n", strerror(-e));
		if (require) fails++;
		printf("%s: %d fail\n", fails ? "FAIL" : "PASS", fails);
		return fails;
	}
	FILE *f = fopen(MAP, "w"); fputs(MAPTEXT, f); fclose(f);
	hwd = start_hwd();
	result("2 nodes: 3 gpio nodes, galat chip aur line chhode", t_nodes());
	result("3 input: shuru ki halat, 200 edges, seqno/ts, kernel pal se app tak", t_input());
	result("4 active_low: value ulti", t_active_low());
	result("5 output: SET se line, ring pe halat", t_output());
	result("6 ijazat: set_uids, input pe SET mana, anjaan node", t_perm());
	result("7 zl-hwd kill -9: line chhoot jaati, naya zl-hwd le leta", t_crash());
	result("8 SIGTERM pe saaf band", t_term());
	if (hwd) stop(&hwd, SIGKILL);
	sim_teardown();
	unlink(MAP);
	printf("%s: %d fail\n", fails ? "FAIL" : "PASS", fails);
	return fails;
}
