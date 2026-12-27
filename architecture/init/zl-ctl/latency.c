// latency.c: "zl-ctl latency": poore system ki latency ek jagah.
//
//   zl-ctl latency [--secs S] [--strict]
//
// 1. sensors: zl-hwd ke har (non-sensitive) node ko S second tak saath-saath padho (har node ka apna thread):
//    rate, seq gap, khoye samples, sample ke pal (ts_ns) se is app tak latency p50/p99/max, producer LATE.
// 2. fusion: zl-sensord ka /hw/orientation, wahi naap.
// 3. audio: zl-audiod ki halat (mic se speaker latency, speaker thread wake, xruns).
// 4. admission: zl-admitd ki halat (har RT CPU kitna bhara).
// 5. services: zl-init ki halat se jin services ke OVERRUNS ya WATCHDOG_KILLS > 0 (root chahiye).
// Jo daemon nahi chal raha uska hissa "nahi chal raha" likh ke chhod diya jaata hai.
// Problem (gap, khoye, xrun, overrun, watchdog) pe line ke aage "!!". --strict: koi "!!" = exit 1.
// Env: ZL_HW_SOCK, ZL_HW_NODES, ZL_SENSOR_SOCK, ZL_AUDIO_STATUS, ZL_ADMIT_STATUS, ZL_CTL_SOCK.
#define _GNU_SOURCE
#include "zl_hw.h"
#include "zl_ring_hot.h"
#include "zl_ring_ctl.h"
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#define MAXN 16
#define MAXS 20000

static const char *env(const char *k, const char *d) { const char *v = getenv(k); return v && *v ? v : d; }
static int problems;

struct meas {
	char sock[108], node[64];
	double secs;
	int ok; char err[160];
	uint32_t rate_cfg; long long late;
	uint64_t n, gaps, lost, first, last;
	uint64_t lat[MAXS]; size_t nl;
};

static int cmp_u64(const void *a, const void *b) { uint64_t x = *(const uint64_t *)a, y = *(const uint64_t *)b; return x < y ? -1 : x > y; }

static void *measure(void *arg)
{
	struct meas *m = arg;
	struct zl_ring_client *c; struct zl_ring_reader *rd; struct zl_stream_info in;
	int e = zl_ring_client_connect(m->sock, "zl-ctl-latency", 1000, &c);
	if (e) { snprintf(m->err, sizeof m->err, "connect: %s", strerror(-e)); return NULL; }
	struct zl_open_opts o = { .cap_token_fd = -1 };
	e = zl_ring_client_open(c, m->node, &o, &rd, &in, m->err, sizeof m->err);
	if (e) { zl_ring_client_destroy(c); return NULL; }
	m->rate_cfg = in.rate_hz;
	uint64_t end = zl_now_ns() + (uint64_t)(m->secs * 1e9); uint32_t ls = 0;
	_Alignas(16) uint8_t buf[256];
	while (zl_now_ns() < end) {
		struct zl_sample_hdr h;
		int l = zl_ring_pop(rd, &h, buf, sizeof buf);
		if (l == -EAGAIN) { zl_ring_wait(rd, zl_now_ns() + 100000000ull); continue; }
		if (l < 0) break;
		uint64_t now = zl_now_ns();
		if (m->n && h.seq != ls + 1) m->gaps++;
		if (!m->n) m->first = h.ts_ns;
		ls = h.seq; m->last = h.ts_ns; m->n++;
		if (m->nl < MAXS) m->lat[m->nl++] = now > h.ts_ns ? now - h.ts_ns : 0;
	}
	struct zl_ring_stats st; zl_ring_stats_get(rd, &st); m->lost = st.lost;
	zl_ring_client_close_stream(c, in.stream_id, rd);
	zl_ring_client_destroy(c);
	m->ok = 1;
	return NULL;
}

static void print_meas(const struct meas *m)
{
	if (!m->ok) { printf("  %-16s nahi khula: %s\n", m->node, m->err); return; }
	double hz = m->n > 1 && m->last > m->first ? (double)(m->n - 1) * 1e9 / (double)(m->last - m->first) : 0;
	uint64_t p50 = 0, p99 = 0, mx = 0;
	if (m->nl) { uint64_t *l = (uint64_t *)m->lat; qsort(l, m->nl, 8, cmp_u64); p50 = l[m->nl / 2]; p99 = l[m->nl * 99 / 100]; mx = l[m->nl - 1]; }
	int bad = m->gaps || m->lost || m->late > 0;
	problems += bad;
	char late[32] = "";
	if (m->late >= 0) snprintf(late, sizeof late, "%lld", m->late);
	printf("  %-16s %7.1f %6llu %5llu %6llu %9.0f %9.0f %9.0f %6s%s\n", m->node, hz, (unsigned long long)m->n, (unsigned long long)m->gaps,
	       (unsigned long long)m->lost, p50 / 1e3, p99 / 1e3, mx / 1e3, late, bad ? "  !!" : "");
}

/* "key ..." line ka baaki hissa */
static int file_line(const char *path, const char *key, char *out, size_t cap)
{
	FILE *f = fopen(path, "re"); if (!f) return -1;
	char l[512]; size_t k = strlen(key); int r = -1;
	while (fgets(l, sizeof l, f)) if (!strncmp(l, key, k) && l[k] == ' ') { snprintf(out, cap, "%s", l + k + 1); out[strcspn(out, "\n")] = 0; r = 0; break; }
	fclose(f); return r;
}

static void sec_audio(void)
{
	const char *p = env("ZL_AUDIO_STATUS", "/run/zl/audio");
	char lat[160], wake[160], xr[32], played[32], mic[160];
	printf("\naudio (zl-audiod, %s):\n", p);
	if (file_line(p, "latency_us", lat, sizeof lat)) { printf("  nahi chal raha\n"); return; }
	file_line(p, "wake_us", wake, sizeof wake); file_line(p, "xruns", xr, sizeof xr); file_line(p, "played", played, sizeof played);
	file_line(p, "mic", mic, sizeof mic);
	int bad = atoll(xr) > 0;
	problems += bad;
	printf("  mic -> speaker latency (us): %s\n  speaker thread wake (us):    %s\n  played %s, xruns %s, mic %s%s\n", lat, wake, played, xr, mic, bad ? "  !!" : "");
}

static void sec_admit(void)
{
	const char *p = env("ZL_ADMIT_STATUS", "/run/zl/admit");
	FILE *f = fopen(p, "re");
	printf("\nadmission (zl-admitd, %s):\n", p);
	if (!f) { printf("  nahi chal raha\n"); return; }
	char l[512]; int nc = 0;
	while (fgets(l, sizeof l, f)) {
		if (!strncmp(l, "cpu ", 4)) printf("  %s", l);
		else if (!strncmp(l, "contract ", 9)) nc++;
	}
	fclose(f);
	printf("  contracts: %d\n", nc);
}

static void sec_services(void)
{
	const char *p = env("ZL_CTL_SOCK", "/run/zl/init.sock");
	printf("\nservices (zl-init, %s):\n", p);
	int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
	struct sockaddr_un a = { .sun_family = AF_UNIX };
	snprintf(a.sun_path, sizeof a.sun_path, "%s", p);
	if (fd < 0 || connect(fd, (struct sockaddr *)&a, sizeof a)) { printf("  nahi mila (%s; zl-init PID 1 hai? root ho?)\n", strerror(errno)); if (fd >= 0) close(fd); return; }
	if (write(fd, "status\n", 7) != 7) { close(fd); return; }
	char buf[16384]; size_t got = 0; ssize_t r;
	while (got < sizeof buf - 1 && (r = read(fd, buf + got, sizeof buf - 1 - got)) > 0) got += (size_t)r;
	buf[got] = 0; close(fd);
	/* header se OVERRUNS aur WATCHDOG_KILLS column dhoondho */
	char *save, *line = strtok_r(buf, "\n", &save);
	if (!line) return;
	int c_name = 0, c_over = -1, c_wd = -1, c_state = -1, col = 0;
	char hdr[1024]; snprintf(hdr, sizeof hdr, "%s", line);
	for (char *s2, *t = strtok_r(hdr, " ", &s2); t; t = strtok_r(NULL, " ", &s2), col++) {
		if (!strcmp(t, "OVERRUNS")) c_over = col; else if (!strcmp(t, "WATCHDOG_KILLS")) c_wd = col; else if (!strcmp(t, "STATE")) c_state = col;
	}
	int n = 0, bad = 0;
	while ((line = strtok_r(NULL, "\n", &save))) {
		char *f[24]; int nf = 0; char cp[1024]; snprintf(cp, sizeof cp, "%s", line);
		for (char *s3, *t = strtok_r(cp, " ", &s3); t && nf < 24; t = strtok_r(NULL, " ", &s3)) f[nf++] = t;
		if (nf <= c_name) continue;
		n++;
		long ov = c_over >= 0 && c_over < nf ? atol(f[c_over]) : 0, wd = c_wd >= 0 && c_wd < nf ? atol(f[c_wd]) : 0;
		if (ov || wd) { bad++; printf("  %-16s state %-10s overruns %ld, watchdog kills %ld  !!\n", f[c_name], c_state >= 0 && c_state < nf ? f[c_state] : "?", ov, wd); }
	}
	problems += bad;
	printf("  %d services, %d mein overrun/watchdog%s\n", n, bad, bad ? "" : " (sab theek)");
}

int zl_ctl_latency(int argc, char **argv)
{
	double secs = 2; int strict = 0;
	for (int i = 2; i < argc; i++) {
		if (!strcmp(argv[i], "--strict")) strict = 1;
		else if (i + 1 < argc && !strcmp(argv[i], "--secs")) secs = atof(argv[++i]);
		else { fprintf(stderr, "use: zl-ctl latency [--secs S] [--strict]\n"); return 2; }
	}
	if (secs <= 0 || secs > 60) secs = 2;
	static struct meas M[MAXN]; int nm = 0;
	const char *hw = env("ZL_HW_SOCK", ZL_HW_SOCK), *nodes = env("ZL_HW_NODES", ZL_HW_NODES_FILE);
	int skipped = 0;
	FILE *f = fopen(nodes, "re");
	if (f) {
		char l[512];
		while (fgets(l, sizeof l, f) && nm < MAXN - 1) {
			char node[64], fmt[32], unit[32], sens[8]; unsigned rate; int readers; unsigned long long samples; long long late;
			if (sscanf(l, "%63s %31s %u %31s %7s %d %llu %lld", node, fmt, &rate, unit, sens, &readers, &samples, &late) != 8) continue;
			if (!strcmp(sens, "yes")) { skipped++; continue; }    /* token chahiye: zl-ctl nahi maangta */
			struct meas *m = &M[nm++]; memset(m, 0, sizeof *m);
			snprintf(m->sock, sizeof m->sock, "%s", hw); snprintf(m->node, sizeof m->node, "%s", node); m->secs = secs; m->late = late;
		}
		fclose(f);
	}
	int hw_nodes = nm;
	const char *ss = env("ZL_SENSOR_SOCK", "/run/zl/sensor.sock");
	if (!access(ss, F_OK)) { struct meas *m = &M[nm++]; memset(m, 0, sizeof *m); snprintf(m->sock, sizeof m->sock, "%s", ss); snprintf(m->node, sizeof m->node, "/hw/orientation"); m->secs = secs; m->late = -1; }
	pthread_t th[MAXN];
	for (int i = 0; i < nm; i++) pthread_create(&th[i], NULL, measure, &M[i]);
	for (int i = 0; i < nm; i++) pthread_join(th[i], NULL);

	printf("zl-ctl latency: %.1f s naapa (latency = sample ke pal se is app tak; ye app normal priority pe)\n\n", secs);
	printf("sensors (zl-hwd, %s):\n", hw);
	if (!f) printf("  nahi chal raha (%s nahi)\n", nodes);
	else {
		printf("  %-16s %7s %6s %5s %6s %9s %9s %9s %6s\n", "NODE", "HZ", "SAMPLE", "GAPS", "KHOYE", "P50_US", "P99_US", "MAX_US", "LATE");
		for (int i = 0; i < hw_nodes; i++) print_meas(&M[i]);
		if (skipped) printf("  (%d sensitive nodes chhode: token chahiye)\n", skipped);
	}
	printf("\nfusion (zl-sensord, %s):\n", ss);
	if (nm > hw_nodes) print_meas(&M[hw_nodes]); else printf("  nahi chal raha\n");
	sec_audio();
	sec_admit();
	sec_services();
	printf("\n%s\n", problems ? "!! wale hisse dekho" : "sab theek");
	return strict && problems ? 1 : 0;
}
