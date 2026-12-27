/* zl_admit.c: libzl-admit, zl-admitd ka client. API: ../include/zl_admit.h */
#define _GNU_SOURCE
#include "zl_admit.h"
#include <errno.h>
#include <poll.h>
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/syscall.h>
#include <sys/un.h>
#include <unistd.h>

static const char *cls_name[] = { "hard", "firm", "soft" };

int zl_admit_connect(const char *sock)
{
	int fd = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0);
	if (fd < 0) return -errno;
	struct sockaddr_un a = { .sun_family = AF_UNIX };
	if (strlen(sock) >= sizeof a.sun_path) { close(fd); return -ENAMETOOLONG; }
	strcpy(a.sun_path, sock);
	if (connect(fd, (struct sockaddr *)&a, sizeof a)) { int e = -errno; close(fd); return e; }
	return fd;
}

static int xfer(int fd, const char *msg, char *rep, size_t cap)
{
	if (send(fd, msg, strlen(msg), MSG_NOSIGNAL) < 0) return -errno;
	struct pollfd p = { fd, POLLIN, 0 };
	int r = poll(&p, 1, 3000);
	if (r == 0) return -ETIMEDOUT;
	if (r < 0) return -errno;
	ssize_t n = recv(fd, rep, cap - 1, 0);
	if (n < 0) return -errno;
	if (n == 0) return -ECONNRESET;
	rep[n] = 0;
	return 0;
}

/* key=value ya key="value with spaces" */
static int getv(const char *line, const char *key, char *out, size_t cap)
{
	size_t kl = strlen(key);
	for (const char *p = line; (p = strstr(p, key)); p += kl) {
		if ((p != line && p[-1] != ' ') || p[kl] != '=') continue;
		const char *v = p + kl + 1, *e;
		if (*v == '"') { v++; e = strchr(v, '"'); if (!e) e = v + strlen(v); }
		else e = v + strcspn(v, " \n");
		size_t n = (size_t)(e - v) < cap - 1 ? (size_t)(e - v) : cap - 1;
		memcpy(out, v, n); out[n] = 0;
		return 0;
	}
	if (cap) out[0] = 0;
	return -1;
}

void zl_admit_parse_reply(const char *line, struct zl_admit_reply *o)
{
	memset(o, 0, sizeof *o);
	o->cpu = -1;
	char v[64];
	o->granted = !strncmp(line, "GRANT", 5);
	if (!getv(line, "id", v, sizeof v)) o->id = (uint32_t)strtoul(v, NULL, 10);
	if (!getv(line, "cpu", v, sizeof v)) o->cpu = atoi(v);
	if (!getv(line, "util", v, sizeof v)) o->util = atof(v);
	if (!getv(line, "applied", v, sizeof v)) o->applied = atoi(v);
	if (!getv(line, "offer_runtime_us", v, sizeof v)) o->offer_runtime_us = (uint32_t)strtoul(v, NULL, 10);
	if (!getv(line, "offer_period_us", v, sizeof v)) o->offer_period_us = (uint32_t)strtoul(v, NULL, 10);
	if (!getv(line, "offer_rate_hz", v, sizeof v)) o->offer_rate_hz = (uint32_t)strtoul(v, NULL, 10);
	getv(line, "why", o->why, sizeof o->why);
	getv(line, "reason", o->reason, sizeof o->reason);
	getv(line, "node", o->offer_node, sizeof o->offer_node);
	getv(line, "token", o->token, sizeof o->token);
}

int zl_admit_request(int fd, const struct zl_admit_req *r, struct zl_admit_reply *out)
{
	char m[ZL_ADMIT_MSG];
	int n = snprintf(m, sizeof m, "ADMIT name=%s class=%s runtime_us=%u period_us=%u", r->name ? r->name : "app",
	                 cls_name[r->cls >= 0 && r->cls <= 2 ? r->cls : 1], r->runtime_us, r->period_us);
	if (r->deadline_us) n += snprintf(m + n, sizeof m - (size_t)n, " deadline_us=%u", r->deadline_us);
	for (int i = 0; i < r->n_streams && i < 8; i++) n += snprintf(m + n, sizeof m - (size_t)n, " stream=%s", r->streams[i]);
	if (r->tid) n += snprintf(m + n, sizeof m - (size_t)n, " tid=%d", (int)r->tid);
	if (n >= (int)sizeof m) return -E2BIG;
	char rep[ZL_ADMIT_MSG];
	int e = xfer(fd, m, rep, sizeof rep);
	if (e) return e;
	if (!strncmp(rep, "MOVED", 5)) {
		/* zl-admitd ne process ko RT CPU ke cgroup mein daala. Ye thread wahan pahunche (cpuset ne affinity
		   badli, par soya thread agle wake pe hi jaata hai), phir APPLY: tab kernel SCHED_DEADLINE dega. */
		struct zl_admit_reply mv; zl_admit_parse_reply(rep, &mv);
		for (int i = 0; i < 1000 && sched_getcpu() != mv.cpu; i++) { sched_yield(); if (i > 10) usleep(100); }
		snprintf(m, sizeof m, "APPLY id=%u", mv.id);
		if ((e = xfer(fd, m, rep, sizeof rep))) return e;
	}
	zl_admit_parse_reply(rep, out);
	return 0;
}

int zl_admit_release(int fd, uint32_t id)
{
	char m[64], rep[256];
	snprintf(m, sizeof m, "RELEASE id=%u", id);
	int e = xfer(fd, m, rep, sizeof rep);
	if (e) return e;
	return strncmp(rep, "OK", 2) ? -ENOENT : 0;
}

int zl_admit_list(int fd, char *buf, size_t cap)
{
	return xfer(fd, "LIST", buf, cap);
}

static void pin_fifo(int cpu, int fifo)
{
	if (cpu >= 0) { cpu_set_t cs; CPU_ZERO(&cs); CPU_SET(cpu, &cs); sched_setaffinity(0, sizeof cs, &cs); }   /* 0 = yahi thread */
	if (fifo > 0) { struct sched_param sp = { .sched_priority = fifo }; sched_setscheduler(0, SCHED_FIFO, &sp); }
}

int zl_admit_rt_thread(const struct zl_admit_rt *o, char *desc, size_t cap, int *cpu_out)
{
	char why[200] = "contract nahi maanga";
	*cpu_out = o->cpu;
	if (o->runtime_us) {
		int fd = zl_admit_connect(o->sock ? o->sock : ZL_ADMIT_SOCK);
		if (fd < 0) snprintf(why, sizeof why, "zl-admitd nahi: %s", strerror(-fd));
		else {
			struct zl_admit_req r = { .name = o->name, .cls = o->cls, .runtime_us = o->runtime_us, .period_us = o->period_us,
			                          .tid = (pid_t)syscall(SYS_gettid) };
			struct zl_admit_reply rep;
			int e = zl_admit_request(fd, &r, &rep);
			if (e) snprintf(why, sizeof why, "zl-admitd se baat nahi: %s", strerror(-e));
			else if (rep.granted && rep.applied) {
				*cpu_out = rep.cpu;
				snprintf(desc, cap, "deadline cpu=%d id=%u runtime_us=%u period_us=%u util=%.3f", rep.cpu, rep.id, o->runtime_us, o->period_us, rep.util);
				return fd;
			} else if (rep.granted) {
				*cpu_out = rep.cpu;
				pin_fifo(rep.cpu, o->fifo);
				snprintf(desc, cap, "fifo cpu=%d prio=%d contract id=%u (sirf hisaab, kernel pe nahi)", rep.cpu, o->fifo, rep.id);
				return fd;
			} else snprintf(why, sizeof why, "DENY why=%s %s", rep.why, rep.reason);
			close(fd);
		}
	}
	pin_fifo(o->cpu, o->fifo);
	snprintf(desc, cap, "fifo cpu=%d prio=%d (%s)", o->cpu, o->fifo, why);
	return -1;
}
