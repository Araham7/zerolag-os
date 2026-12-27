/* zl-play: zl-audiod pe awaaz bajao (libzl-audio ka chhota CLI).
 *   zl-play [--sock P] [--slots N] [--name N] tone HZ MS [DB]   (sine, DB dBFS, default -6)
 *   zl-play [--sock P] [--slots N] [--name N] raw FILE|-        (s16le, 48 kHz, mono)
 *   --volume DB: is app ka volume (zl-audiod mein, mix se pehle)
 *   zl-play [--sock P] volume ID DB                              (chalti app ka volume, id status file se)
 */
#define _GNU_SOURCE
#include "zl_audio.h"
#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static int usage(void)
{
	fprintf(stderr, "zl-play [--sock P] [--slots N] [--name N] tone HZ MS [DB]\n"
	                "zl-play [--sock P] [--slots N] [--name N] raw FILE|-   (s16le 48 kHz mono)\n"
	                "  [--volume DB]   is app ka volume\nzl-play [--sock P] volume ID DB\n");
	return 2;
}

int main(int argc, char **argv)
{
	const char *sock = ZL_AUDIO_PLAY_SOCK, *name = "zl-play";
	uint32_t slots = 16;
	int i = 1, have_vol = 0; float vol = 0;
	for (; i + 1 < argc && !strncmp(argv[i], "--", 2); i += 2) {
		if (!strcmp(argv[i], "--sock")) sock = argv[i + 1];
		else if (!strcmp(argv[i], "--slots")) slots = (uint32_t)atoi(argv[i + 1]);
		else if (!strcmp(argv[i], "--name")) name = argv[i + 1];
		else if (!strcmp(argv[i], "--volume")) { vol = (float)atof(argv[i + 1]); have_vol = 1; }
		else return usage();
	}
	if (i >= argc) return usage();
	if (!strcmp(argv[i], "volume")) {
		if (i + 2 >= argc) return usage();
		int e = zl_audio_volume_by_id(sock, (uint32_t)atoi(argv[i + 1]), (float)atof(argv[i + 2]));
		if (e) { fprintf(stderr, "zl-play: volume: %s\n", strerror(-e)); return 1; }
		return 0;
	}
	int tone = !strcmp(argv[i], "tone");
	if (!tone && strcmp(argv[i], "raw")) return usage();
	double hz = 0, amp = 0; long ms = 0; FILE *in = NULL;
	if (tone) {
		if (i + 2 >= argc) return usage();
		hz = atof(argv[i + 1]); ms = atol(argv[i + 2]);
		amp = 32767.0 * pow(10.0, (i + 3 < argc ? atof(argv[i + 3]) : -6.0) / 20.0);
		if (hz <= 0 || hz >= 24000 || ms <= 0 || amp > 32767) return usage();
	} else {
		if (i + 1 >= argc) return usage();
		in = strcmp(argv[i + 1], "-") ? fopen(argv[i + 1], "rb") : stdin;
		if (!in) { perror(argv[i + 1]); return 1; }
	}
	struct zl_audio_play *p; char why[160];
	int e = zl_audio_play_open(sock, name, slots, &p, why, sizeof why);
	if (e) { fprintf(stderr, "zl-play: %s: %s %s\n", sock, strerror(-e), why); return 1; }
	if (have_vol) zl_audio_play_volume(p, vol);
	struct timespec t0; clock_gettime(CLOCK_MONOTONIC, &t0);
	long n = 0; double ph = 0, dph = 2 * M_PI * hz / 48000.0;
	int16_t b[ZL_AUDIO_FRAMES];
	for (;; n++) {
		if (tone) {
			if (n >= ms) break;
			for (int k = 0; k < ZL_AUDIO_FRAMES; k++) { b[k] = (int16_t)lrint(amp * sin(ph)); ph += dph; }
			if (ph > 2 * M_PI) ph = fmod(ph, 2 * M_PI);
		} else {
			size_t got = fread(b, sizeof b[0], ZL_AUDIO_FRAMES, in);
			if (!got) break;
			if (got < ZL_AUDIO_FRAMES) memset(b + got, 0, (ZL_AUDIO_FRAMES - got) * sizeof b[0]);
		}
		e = zl_audio_play_write(p, b, 1000);
		if (e) { fprintf(stderr, "zl-play: likh nahi paaya: %s\n", strerror(-e)); break; }
	}
	/* jo ring mein bacha hai woh bajne do */
	for (int w = 0; w < 2000 && zl_audio_play_queued(p); w++) { struct timespec ts = { 0, 1000000 }; nanosleep(&ts, NULL); }
	struct timespec t1; clock_gettime(CLOCK_MONOTONIC, &t1);
	double sec = (double)(t1.tv_sec - t0.tv_sec) + (double)(t1.tv_nsec - t0.tv_nsec) / 1e9;
	fprintf(stderr, "zl-play: %ld ms awaaz %.2f s mein bheji (buffer %u ms)\n", n, sec, slots);
	zl_audio_play_close(p);
	if (in && in != stdin) fclose(in);
	return e ? 1 : 0;
}
