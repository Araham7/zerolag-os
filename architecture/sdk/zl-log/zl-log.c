/* zl-log: logs padhna aur shell se likhna.
 *   zl-log show [-n N] [--level E|W|I|D] [--name NAME] [-f] [--file F]   (zl.log.1 + zl.log; -f = naye aate raho)
 *   zl-log send LEVEL TEXT...                                             (libzl-log se, jaise koi bhi app)
 */
#define _GNU_SOURCE
#include "zl_log.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int keep(const char *l, int maxlv, const char *name)
{
	char lv; char who[64];
	if (sscanf(l, "%*s %c %63s", &lv, who) != 2) return 0;
	const char *q = strchr("EWID", lv); if (!q || (q - "EWID") > maxlv) return 0;
	if (name) { char *b = strchr(who, '['); if (b) *b = 0; if (strcmp(who, name)) return 0; }
	return 1;
}

int main(int argc, char **argv)
{
	if (argc >= 3 && !strcmp(argv[1], "send")) {
		const char *q = strchr("EWID", argv[2][0]); int lv = q ? (int)(q - "EWID") : ZL_I;
		char text[512] = ""; size_t o = 0;
		for (int i = 3; i < argc && o < sizeof text - 2; i++) o += (size_t)snprintf(text + o, sizeof text - o, "%s%s", i > 3 ? " " : "", argv[i]);
		if (lv > zl_log_level) zl_log_level = lv;
		zl_log_thread_init("zl-log", 16);
		ZL_LOG(lv, "%s", text);
		zl_log_flush();
		return 0;
	}
	if (argc < 2 || strcmp(argv[1], "show")) { fprintf(stderr, "zl-log show [-n N] [--level L] [--name NAME] [-f] [--file F]\nzl-log send LEVEL TEXT\n"); return 2; }
	const char *file = ZL_LOG_FILE, *name = NULL; int n = 0, follow = 0, maxlv = ZL_D;
	for (int i = 2; i < argc; i++) {
		if (!strcmp(argv[i], "-f")) follow = 1;
		else if (i + 1 < argc && !strcmp(argv[i], "-n")) n = atoi(argv[++i]);
		else if (i + 1 < argc && !strcmp(argv[i], "--file")) file = argv[++i];
		else if (i + 1 < argc && !strcmp(argv[i], "--name")) name = argv[++i];
		else if (i + 1 < argc && !strcmp(argv[i], "--level")) { const char *q = strchr("EWID", argv[++i][0]); maxlv = q ? (int)(q - "EWID") : ZL_D; }
		else { fprintf(stderr, "zl-log: anjaan option %s\n", argv[i]); return 2; }
	}
	static char *ring[10000]; int head = 0, cnt = 0, cap = n > 0 && n < 10000 ? n : 10000;
	char rot[300]; snprintf(rot, sizeof rot, "%s.1", file);
	const char *files[2] = { rot, file };
	char l[1024];
	for (int k = 0; k < 2; k++) {
		FILE *f = fopen(files[k], "re"); if (!f) continue;
		while (fgets(l, sizeof l, f)) {
			if (!keep(l, maxlv, name)) continue;
			if (n > 0) { free(ring[head]); ring[head] = strdup(l); head = (head + 1) % cap; if (cnt < cap) cnt++; }
			else fputs(l, stdout);
		}
		fclose(f);
	}
	if (n > 0) for (int i = 0; i < cnt; i++) fputs(ring[(head - cnt + i + cap) % cap], stdout);
	fflush(stdout);
	if (!follow) return 0;
	struct stat st; FILE *f = fopen(file, "re"); if (!f) return 1;
	fseek(f, 0, SEEK_END); fstat(fileno(f), &st); ino_t ino = st.st_ino;
	for (;;) {
		while (fgets(l, sizeof l, f)) if (keep(l, maxlv, name)) { fputs(l, stdout); fflush(stdout); }
		clearerr(f); usleep(200000);
		struct stat s2;
		if (!stat(file, &s2) && s2.st_ino != ino) { fclose(f); f = fopen(file, "re"); if (!f) return 1; ino = s2.st_ino; }   /* rotation */
	}
}
