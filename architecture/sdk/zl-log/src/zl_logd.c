/* zl_logd.c: zl-logd: saare processes ke logs ek file mein.
 *
 * libzl-log ka flusher SEQPACKET pe lines bhejta hai: "<ts_ns> <L> <tid> <thread> <text>". zl-logd har line ke
 * aage process ka naam aur pid kernel se (SO_PEERCRED + /proc/PID/comm) lagata hai, taaki koi doosre ka naam na
 * le sake, aur file mein likhta hai:  "  54.292911 W zl-audiod[123:124] audio-spk: xrun 3"
 * File --max-kb se badi = zl.log -> zl.log.1 (purana zl.log.1 hat jaata hai). --console: stderr pe bhi.
 */
#define _GNU_SOURCE
#include "zl_log.h"
#include "../../../init/zl-init/zl_service.h"
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#define MAXC 64
static volatile sig_atomic_t g_stop;
static void on_sig(int s) { (void)s; g_stop = 1; }

struct cl { int fd; pid_t pid; char name[16]; };

int zl_logd_main(int argc, char **argv)
{
	const char *sock = ZL_LOG_SOCK, *file = ZL_LOG_FILE;
	long max_kb = 1024; int console = 0;
	for (int i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "--console")) console = 1;
		else if (i + 1 < argc && !strcmp(argv[i], "--sock")) sock = argv[++i];
		else if (i + 1 < argc && !strcmp(argv[i], "--file")) file = argv[++i];
		else if (i + 1 < argc && !strcmp(argv[i], "--max-kb")) max_kb = atol(argv[++i]);
		else { fprintf(stderr, "zl-logd [--sock P] [--file F] [--max-kb N] [--console]\n"); return 2; }
	}
	if (max_kb < 1) max_kb = 1;
	char dir[256]; snprintf(dir, sizeof dir, "%s", file);
	char *sl = strrchr(dir, '/'); if (sl && sl != dir) { *sl = 0; mkdir(dir, 0755); }
	char rot[300]; snprintf(rot, sizeof rot, "%s.1", file);
	int out = open(file, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0644);
	if (out < 0) { fprintf(stderr, "zl-logd: %s: %s\n", file, strerror(errno)); return 1; }
	struct stat sb; fstat(out, &sb); long long size = sb.st_size;
	signal(SIGPIPE, SIG_IGN);
	struct sigaction sa = { .sa_handler = on_sig };
	sigaction(SIGTERM, &sa, NULL); sigaction(SIGINT, &sa, NULL);
	int lfd = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
	struct sockaddr_un a = { .sun_family = AF_UNIX };
	snprintf(a.sun_path, sizeof a.sun_path, "%s", sock);
	unlink(sock);
	if (lfd < 0 || bind(lfd, (struct sockaddr *)&a, sizeof a) || listen(lfd, 16)) { perror("zl-logd: socket"); return 1; }
	chmod(sock, 0666);
	struct cl C[MAXC]; for (int i = 0; i < MAXC; i++) C[i].fd = -1;
	unsigned long long lines = 0, rotations = 0;
	fprintf(stderr, "zl-logd: %s -> %s (max %ld KB)\n", sock, file, max_kb);
	zl_service_ready();
	int wd = zl_service_watchdog_ms();
	while (!g_stop) {
		struct pollfd p[MAXC + 1]; int map[MAXC + 1], np = 0;
		p[np].fd = lfd; p[np].events = POLLIN; map[np++] = -1;
		for (int i = 0; i < MAXC; i++) if (C[i].fd >= 0) { p[np].fd = C[i].fd; p[np].events = POLLIN; map[np++] = i; }
		int r = poll(p, (nfds_t)np, wd ? wd / 2 : 500);
		if (wd) zl_service_alive();
		if (r <= 0) continue;
		if (p[0].revents & POLLIN) {
			int fd = accept4(lfd, NULL, NULL, SOCK_CLOEXEC | SOCK_NONBLOCK);
			int s = -1; for (int i = 0; i < MAXC; i++) if (C[i].fd < 0) { s = i; break; }
			struct ucred uc; socklen_t ul = sizeof uc;
			if (fd >= 0 && (s < 0 || getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &uc, &ul))) { close(fd); fd = -1; }
			if (fd >= 0) {
				C[s].fd = fd; C[s].pid = uc.pid; snprintf(C[s].name, sizeof C[s].name, "?");
				char pp[64]; snprintf(pp, sizeof pp, "/proc/%d/comm", (int)uc.pid);
				FILE *f = fopen(pp, "re"); if (f) { if (fgets(C[s].name, sizeof C[s].name, f)) C[s].name[strcspn(C[s].name, "\n")] = 0; fclose(f); }
			}
		}
		for (int j = 1; j < np; j++) {
			if (!p[j].revents) continue;
			struct cl *c = &C[map[j]];
			char m[4097];
			ssize_t n = recv(c->fd, m, sizeof m - 1, MSG_DONTWAIT);
			if (n <= 0) { if (n == 0 || (errno != EAGAIN && errno != EINTR)) { close(c->fd); c->fd = -1; } continue; }
			m[n] = 0;
			char outb[8192]; size_t o = 0;
			char *save;
			for (char *ln = strtok_r(m, "\n", &save); ln; ln = strtok_r(NULL, "\n", &save)) {
				unsigned long long ts; char lv; int tid; char th[17]; int off = 0;
				if (sscanf(ln, "%llu %c %d %16s %n", &ts, &lv, &tid, th, &off) < 4 || !off) continue;   /* galat line chhodo */
				if (!strchr("EWID", lv)) continue;
				int w = snprintf(outb + o, sizeof outb - o, "%5llu.%06llu %c %s[%d:%d] %s: %s\n", ts / 1000000000ull, ts / 1000 % 1000000ull,
				                 lv, c->name, (int)c->pid, tid, th, ln + off);
				if (w < 0 || (size_t)w >= sizeof outb - o) break;
				o += (size_t)w; lines++;
			}
			if (!o) continue;
			if (write(out, outb, o) < 0) continue;
			if (console) (void)!write(2, outb, o);
			size += (long long)o;
			if (size > max_kb * 1024) {           /* rotation */
				close(out); rename(file, rot); rotations++;
				out = open(file, O_WRONLY | O_CREAT | O_TRUNC | O_APPEND | O_CLOEXEC, 0644);
				size = 0;
				if (out < 0) { fprintf(stderr, "zl-logd: %s: %s\n", file, strerror(errno)); return 1; }
			}
		}
	}
	for (int i = 0; i < MAXC; i++) if (C[i].fd >= 0) close(C[i].fd);
	close(lfd); unlink(sock); close(out);
	fprintf(stderr, "zl-logd: band (%llu lines, %llu rotations)\n", lines, rotations);
	return 0;
}
