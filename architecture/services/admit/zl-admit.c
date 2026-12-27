/* zl-admit: zl-admitd ka CLI.
 *   zl-admit ls
 *   zl-admit request --runtime US --period US [--deadline US] [--class hard|firm|soft] [--stream NODE@HZ]... [--hold S] [--name N]
 * --hold: contract itne second rakho (aur is process ke thread pe lagao agar zl-admitd --apply hai), phir chhodo.
 * Env: ZL_ADMIT_SOCK.
 */
#define _GNU_SOURCE
#include "zl_admit.h"
#include <stdio.h>
#include <time.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

int main(int argc, char **argv)
{
	const char *sock = getenv("ZL_ADMIT_SOCK") ? getenv("ZL_ADMIT_SOCK") : ZL_ADMIT_SOCK;
	if (argc < 2) goto use;
	int fd = zl_admit_connect(sock);
	if (fd < 0) { fprintf(stderr, "zl-admit: %s: %s (zl-admitd chal raha hai?)\n", sock, strerror(-fd)); return 1; }
	if (!strcmp(argv[1], "ls")) {
		char b[ZL_ADMIT_MSG];
		if (zl_admit_list(fd, b, sizeof b)) return 1;
		fputs(b, stdout); return 0;
	}
	if (strcmp(argv[1], "request")) goto use;
	struct zl_admit_req r = { .name = "zl-admit", .cls = ZL_CLASS_FIRM };
	int hold = 0;
	for (int i = 2; i + 1 < argc; i += 2) {
		const char *k = argv[i], *v = argv[i + 1];
		if (!strcmp(k, "--runtime")) r.runtime_us = (uint32_t)atoi(v);
		else if (!strcmp(k, "--period")) r.period_us = (uint32_t)atoi(v);
		else if (!strcmp(k, "--deadline")) r.deadline_us = (uint32_t)atoi(v);
		else if (!strcmp(k, "--class")) r.cls = !strcmp(v, "hard") ? 0 : !strcmp(v, "soft") ? 2 : 1;
		else if (!strcmp(k, "--stream") && r.n_streams < 8) r.streams[r.n_streams++] = v;
		else if (!strcmp(k, "--hold")) hold = atoi(v);
		else if (!strcmp(k, "--min-runtime")) r.min_runtime_us = (uint32_t)atoi(v);
		else if (!strcmp(k, "--name")) r.name = v;
		else goto use;
	}
	if (hold) r.tid = gettid();   /* ye thread khud (library isi pe SCHED_DEADLINE lagwati hai) */
	struct zl_admit_reply o;
	int e = zl_admit_request(fd, &r, &o);
	if (e) { fprintf(stderr, "zl-admit: %s\n", strerror(-e)); return 1; }
	if (o.granted) {
		printf("GRANT contract %u, CPU %d (ab %.3f bhara)%s%s%s\n", o.id, o.cpu, o.util, o.applied ? ", is thread pe SCHED_DEADLINE" : "",
		       o.token[0] ? ", token chahiye: " : "", o.token);
		/* hold: contract rakho, aur zl-admitd runtime badle (RENEG) to batao */
		for (time_t end = time(NULL) + hold; hold && time(NULL) < end;) {
			struct zl_admit_reneg ev;
			if (zl_admit_event(fd, &ev, 200) == 1)
				printf("RENEG contract %u: ab %u us har %u us (maanga %u): %s\n", ev.id, ev.runtime_us, ev.period_us, ev.want_us, ev.reason);
		}
		return 0;
	}
	printf("DENY (%s): %s\n", o.why, o.reason);
	if (o.offer_runtime_us) printf("  offer: %u us har %u us, ya %u us har %u us\n", o.offer_runtime_us, r.period_us, r.runtime_us, o.offer_period_us);
	if (o.offer_rate_hz) printf("  offer: %s %u Hz tak\n", o.offer_node, o.offer_rate_hz);
	return 3;
use:
	fprintf(stderr, "zl-admit ls\nzl-admit request --runtime US --period US [--deadline US] [--class hard|firm|soft] [--stream NODE@HZ] [--min-runtime US] [--hold S]\n");
	return 2;
}
