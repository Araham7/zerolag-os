/* zl_sensord.c: zl-sensord (Layer 7) pehla version: /hw/gyro + /hw/accel -> Madgwick filter -> /hw/orientation.
 *
 * Filter gyro ke har sample pe chalta hai (dt = do gyro samples ke ts ka farak), accel ka sabse taza
 * sample saath leta hai. Gyro akela samay ke saath bhatakta hai (bias); accel gravity se roll/pitch ko
 * sahi rakhta hai. Yaw ke liye accel kuch nahi bata sakta (magnetometer aage), wo sirf gyro se.
 * Madgwick, "An efficient orientation filter for inertial and inertial/magnetic sensor arrays" (2010),
 * IMU wala gradient-descent version, apne code mein.
 *
 * Output: /hw/orientation (ZL_FMT_ORIENT) apne zl-ring server pe (/run/zl/sensor.sock), --rate pe.
 * Sample ka ts = us gyro sample ka ts jisse ye bana (poore raste ki latency naap sakte ho).
 */
#define _GNU_SOURCE
#include "zl_hw.h"
#include "zl_ring_hot.h"
#include "zl_ring_ctl.h"
#include "zl_log.h"
#include "zl_trace.h"
#include "zl_admit.h"
#include "../../../init/zl-init/zl_service.h"
#include <errno.h>
#include <math.h>
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

static struct {
	const char *hw_sock, *out_sock, *gyro, *accel, *status;
	uint32_t rate;
	double beta;
	int cpu, fifo, no_mlock;
	const char *admit_sock;
	uint32_t admit_rt;               /* >0: fusion thread ka contract zl-admitd se */
	int admit_fd;
	char rt_desc[256];
	struct zl_ring *out;
	struct zl_ring_server *srv;
	_Atomic uint64_t gyro_n, accel_n, out_n, resets, opens, no_accel;
	_Atomic uint32_t state;          /* 0 judna, 1 chalu, 2 zl-hwd nahi */
	double q[4];
} S;

static volatile sig_atomic_t g_stop;
static void on_sig(int x) { (void)x; g_stop = 1; }
static void msleep(int ms) { struct timespec ts = { ms / 1000, (long)(ms % 1000) * 1000000L }; nanosleep(&ts, NULL); }

/* ---- Madgwick IMU ---- */
static void q_norm(double *q)
{
	double n = sqrt(q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3]);
	if (n > 0) for (int i = 0; i < 4; i++) q[i] /= n;
}

/* accel se shuruaat: roll, pitch gravity se, yaw 0 */
static void q_from_accel(double *q, double ax, double ay, double az)
{
	double r = atan2(ay, az), p = atan2(-ax, sqrt(ay * ay + az * az));
	double cr = cos(r / 2), sr = sin(r / 2), cp = cos(p / 2), sp = sin(p / 2);
	q[0] = cr * cp; q[1] = sr * cp; q[2] = cr * sp; q[3] = -sr * sp;
	q_norm(q);
}

static void madgwick(double *q, double gx, double gy, double gz, double ax, double ay, double az, double beta, double dt)
{
	double q0 = q[0], q1 = q[1], q2 = q[2], q3 = q[3];
	double d0 = 0.5 * (-q1 * gx - q2 * gy - q3 * gz);
	double d1 = 0.5 * (q0 * gx + q2 * gz - q3 * gy);
	double d2 = 0.5 * (q0 * gy - q1 * gz + q3 * gx);
	double d3 = 0.5 * (q0 * gz + q1 * gy - q2 * gx);
	double an = sqrt(ax * ax + ay * ay + az * az);
	if (beta > 0 && an > 0) {
		ax /= an; ay /= an; az /= an;
		/* f = (anumaan se gravity) - (naapi gravity), J = df/dq */
		double f0 = 2 * (q1 * q3 - q0 * q2) - ax;
		double f1 = 2 * (q0 * q1 + q2 * q3) - ay;
		double f2 = 2 * (0.5 - q1 * q1 - q2 * q2) - az;
		double s0 = -2 * q2 * f0 + 2 * q1 * f1;
		double s1 = 2 * q3 * f0 + 2 * q0 * f1 - 4 * q1 * f2;
		double s2 = -2 * q0 * f0 + 2 * q3 * f1 - 4 * q2 * f2;
		double s3 = 2 * q1 * f0 + 2 * q2 * f1;
		double sn = sqrt(s0 * s0 + s1 * s1 + s2 * s2 + s3 * s3);
		if (sn > 0) { d0 -= beta * s0 / sn; d1 -= beta * s1 / sn; d2 -= beta * s2 / sn; d3 -= beta * s3 / sn; }
	}
	q[0] += d0 * dt; q[1] += d1 * dt; q[2] += d2 * dt; q[3] += d3 * dt;
	q_norm(q);
}

static void q_euler(const double *q, double *roll, double *pitch, double *yaw)
{
	*roll = atan2(2 * (q[0] * q[1] + q[2] * q[3]), 1 - 2 * (q[1] * q[1] + q[2] * q[2]));
	double sp = 2 * (q[0] * q[2] - q[3] * q[1]);
	*pitch = sp >= 1 ? M_PI / 2 : sp <= -1 ? -M_PI / 2 : asin(sp);
	*yaw = atan2(2 * (q[0] * q[3] + q[1] * q[2]), 1 - 2 * (q[2] * q[2] + q[3] * q[3]));
}

static struct zl_stream *open_vec3(const char *node, uint32_t rate)
{
	struct zl_stream_opts o = { .open = { .rate_hz = rate, .wait_mode = ZL_WAIT_FUTEX, .cap_token_fd = -1, .history = 0 },
	                            .client_name = "zl-sensord", .retry_ms = 2000, .check_ms = 50 };
	struct zl_stream *s;
	return zl_stream_open(S.hw_sock, node, &o, &s) ? NULL : s;
}

static void *fusion_thread(void *arg)
{
	(void)arg;
	pthread_setname_np(pthread_self(), "sensord-fusion");
	zl_log_thread_init("fusion", 64);
	zl_trace_thread_init("fusion", 4096);
	/* RT: pehle zl-admitd se contract (SCHED_DEADLINE, gyro ka 1 ms period), warna --cpu/--fifo */
	struct zl_admit_rt ro = { .sock = S.admit_sock, .name = "zl-sensord.fusion", .cls = ZL_CLASS_FIRM,
	                          .runtime_us = S.admit_rt, .period_us = 1000, .cpu = S.cpu, .fifo = S.fifo };
	int rcpu; (void)rcpu;
	S.admit_fd = zl_admit_rt_thread(&ro, S.rt_desc, sizeof S.rt_desc, &rcpu);
	ZL_LOG(S.admit_rt && S.admit_fd < 0 ? ZL_W : ZL_I, "fusion thread: %s", S.rt_desc);
	uint32_t oseq = 0;
	while (!g_stop) {
		struct zl_stream *g = open_vec3(S.gyro, 0), *a = g ? open_vec3(S.accel, 0) : NULL;
		if (!g || !a) { if (g) zl_stream_close(g); if (S.state != 2) ZL_LOG(ZL_W, "%s / %s nahi khule, dobara koshish", S.gyro, S.accel); S.state = 2; msleep(200); continue; }
		S.opens++; S.state = 1;
		ZL_LOG(ZL_I, "%s + %s khule, fusion chalu", S.gyro, S.accel);
		int have_q = 0, have_a = 0; uint64_t last_ts = 0, n = 0, a_ts = 0;
		double ax = 0, ay = 0, az = 0;
		uint32_t decim = 1, settle = 0;
		while (!g_stop) {
			struct zl_sample_hdr h; struct zl_hw_vec3 v;
			int l;
			while ((l = zl_stream_pop(a, &h, &v, sizeof v)) == (int)sizeof v) { ax = v.x; ay = v.y; az = v.z; a_ts = h.ts_ns; have_a = 1; S.accel_n++; }
			if (l < 0 && l != -EAGAIN) break;
			l = zl_stream_pop(g, &h, &v, sizeof v);
			if (l == -EAGAIN) {
				int w = zl_stream_wait(g, zl_now_ns() + 200000000ull);
				if (w == 0 || w == -ETIMEDOUT || w == -EINTR || w == -EAGAIN) continue;
				break;
			}
			if (l < 0) break;
			if (l != (int)sizeof v) continue;
			S.gyro_n++;
			/* accel taza hai? (gyro ke 20 ms ke andar). Purana accel (zl-hwd restart ke baad) galat roll dega */
			uint64_t age = h.ts_ns > a_ts ? h.ts_ns - a_ts : a_ts - h.ts_ns;
			int fresh = have_a && age < 20000000ull;
			if (!have_q || (h.flags & ZL_F_DISCONT) || h.ts_ns - last_ts > 50000000ull || h.ts_ns <= last_ts) {
				/* pehla sample, ya bada gap/DISCONT (zl-hwd restart): taaza accel se dobara shuru */
				if (!fresh) { S.no_accel++; have_q = 0; continue; }
				q_from_accel(S.q, ax, ay, az);
				if (S.out_n || n) { S.resets++; ZL_LOG(ZL_W, "filter reset %llu (DISCONT ya gap), taaze accel se shuru", (unsigned long long)S.resets); }
				have_q = 1; last_ts = h.ts_ns; settle = 200; n = 0;
				continue;
			}
			double dt = (double)(h.ts_ns - last_ts) * 1e-9;
			last_ts = h.ts_ns;
			ZL_TRACE_BEGIN("madgwick");
			madgwick(S.q, v.x, v.y, v.z, ax, ay, az, fresh ? S.beta : 0, dt);   /* accel purana: sirf gyro */
			ZL_TRACE_END("madgwick");
			if (settle) settle--;
			if (n++ == 0) { long d = lrint(1.0 / dt / S.rate); decim = d > 0 ? (uint32_t)d : 1; }   /* 1000 Hz gyro, 200 Hz out = 5 */
			if (n % decim) continue;
			struct zl_hw_orient o = { (float)S.q[0], (float)S.q[1], (float)S.q[2], (float)S.q[3], 0, 0, 0, settle ? ZL_ORIENT_SETTLING : 0 };
			double r, p, y; q_euler(S.q, &r, &p, &y);
			o.roll = (float)r; o.pitch = (float)p; o.yaw = (float)y;
			zl_ring_push(S.out, &o, sizeof o, h.ts_ns, oseq++, (uint16_t)(h.flags & ZL_F_DISCONT));
			S.out_n++;
		}
		zl_stream_close(g); zl_stream_close(a);
		S.state = 2;
		if (!g_stop) msleep(100);
	}
	return NULL;
}

static void write_status(void)
{
	if (!S.status) return;
	char tmp[256]; snprintf(tmp, sizeof tmp, "%s.tmp", S.status);
	FILE *f = fopen(tmp, "we"); if (!f) return;
	static const char *st[] = { "judna", "chalu", "zl-hwd_nahi" };
	double r, p, y; q_euler(S.q, &r, &p, &y);
	fprintf(f, "rt %s\n", S.rt_desc);
	fprintf(f, "state %s\ngyro %llu\naccel %llu\nout %llu\nresets %llu\nopens %llu\nbeta %.3f\nrate %u\norientation_deg %.2f %.2f %.2f\n",
	        st[S.state % 3], (unsigned long long)S.gyro_n, (unsigned long long)S.accel_n, (unsigned long long)S.out_n,
	        (unsigned long long)S.resets, (unsigned long long)S.opens, S.beta, S.rate, r * 57.2958, p * 57.2958, y * 57.2958);
	fclose(f);
	rename(tmp, S.status);
}

static int usage(void)
{
	fprintf(stderr, "zl-sensord [--hw-sock P] [--out-sock P] [--gyro NODE] [--accel NODE] [--rate HZ] [--beta B]\n"
	                "           [--status F] [--cpu C] [--fifo PRIO] [--admit-runtime-us N] [--admit-sock P] [--no-mlock]\n");
	return 2;
}

int zl_sensord_main(int argc, char **argv)
{
	memset(&S, 0, sizeof S);
	S.hw_sock = ZL_HW_SOCK; S.out_sock = "/run/zl/sensor.sock"; S.gyro = "/hw/gyro"; S.accel = "/hw/accel";
	S.status = "/run/zl/sensord"; S.rate = 200; S.beta = 0.1; S.cpu = -1; S.q[0] = 1; S.admit_fd = -1;
	for (int i = 1; i < argc; i++) {
		const char *k = argv[i], *v = i + 1 < argc ? argv[i + 1] : NULL;
		if (!strcmp(k, "--no-mlock")) { S.no_mlock = 1; continue; }
		if (!v) return usage();
		i++;
		if (!strcmp(k, "--hw-sock")) S.hw_sock = v;
		else if (!strcmp(k, "--out-sock")) S.out_sock = v;
		else if (!strcmp(k, "--gyro")) S.gyro = v;
		else if (!strcmp(k, "--accel")) S.accel = v;
		else if (!strcmp(k, "--rate")) S.rate = (uint32_t)atoi(v);
		else if (!strcmp(k, "--beta")) S.beta = atof(v);
		else if (!strcmp(k, "--status")) S.status = v;
		else if (!strcmp(k, "--cpu")) S.cpu = atoi(v);
		else if (!strcmp(k, "--fifo")) S.fifo = atoi(v);
		else if (!strcmp(k, "--admit-runtime-us")) S.admit_rt = (uint32_t)atoi(v);
		else if (!strcmp(k, "--admit-sock")) S.admit_sock = v;
		else return usage();
	}
	if (!S.rate || S.rate > 10000 || S.beta < 0 || S.beta > 10) return usage();
	signal(SIGPIPE, SIG_IGN);
	struct sigaction sa = { .sa_handler = on_sig };
	sigaction(SIGTERM, &sa, NULL); sigaction(SIGINT, &sa, NULL);
	if (!S.no_mlock && mlockall(MCL_CURRENT | MCL_FUTURE)) fprintf(stderr, "zl-sensord: mlockall: %s\n", strerror(errno));
	uint32_t slots = 64; while (slots < S.rate && slots < 4096) slots <<= 1;
	struct zl_ring_params p = { .name = "/hw/orientation", .slot_payload = sizeof(struct zl_hw_orient), .slot_count = slots,
	                            .sample_format = ZL_FMT_ORIENT, .flags = S.no_mlock ? ZL_RING_NO_MLOCK : 0,
	                            .schema_hash = zl_hw_schema_hash(ZL_FMT_ORIENT, "rad"), .period_ns = 1000000000ull / S.rate };
	int e = zl_ring_create(&p, &S.out);
	if (e) { fprintf(stderr, "zl-sensord: ring: %s\n", strerror(-e)); return 1; }
	struct zl_ring_server_opts so = { .path = S.out_sock, .name = "zl-sensord" };
	if ((e = zl_ring_server_create(&so, &S.srv))) { fprintf(stderr, "zl-sensord: %s: %s\n", S.out_sock, strerror(-e)); return 1; }
	struct zl_node_policy pol = { .any = 1 };
	zl_ring_server_add_node(S.srv, "/hw/orientation", S.out, S.rate, &pol);
	pthread_t th;
	pthread_create(&th, NULL, fusion_thread, NULL);
	fprintf(stderr, "zl-sensord: %s + %s -> /hw/orientation %u Hz (beta %.3f), %s\n", S.gyro, S.accel, S.rate, S.beta, S.out_sock);
	zl_service_ready();
	int wd = zl_service_watchdog_ms();
	uint64_t next = zl_now_ns();
	while (!g_stop) {
		zl_ring_server_run_once(S.srv, 20);
		if (wd) zl_service_alive();
		if (zl_now_ns() >= next) { write_status(); next = zl_now_ns() + 500000000ull; }
	}
	pthread_join(th, NULL);
	if (S.admit_fd >= 0) close(S.admit_fd);         /* contract khatam */
	write_status();
	zl_ring_server_destroy(S.srv);
	zl_ring_destroy(S.out);
	fprintf(stderr, "zl-sensord: band\n");
	return 0;
}
