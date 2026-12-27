/* zl-display-demo: pehla zl-display app. Ek "ungli se drawing" window: jahan touch,
 * wahan rang. Har touch pe sirf badla hissa commit hota hai, aur us touch ka kernel time
 * commit ke saath jaata hai, taaki compositor "touch -> app -> screen" naap sake.
 *
 * Chalana: zl-display-demo [--socket PATH]   (compositor --server ke saath chalna chahiye)
 */
#define _GNU_SOURCE
#include "zl/display.h"

#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define W 800
#define H 500

static uint32_t canvas[W * H];                 /* app ki apni poori tasveer */
struct box { int x0, y0, x1, y1; };            /* x1/y1 exclusive; x1 <= x0 = khaali */
static struct box stale[2];                    /* har buffer mein canvas ka kaunsa hissa purana hai */
static uint64_t pend_ts;                       /* sabse purana touch jiska jawab abhi commit nahi hua */
static int painted, last_x = -1, last_y = -1, inputs;

static void grow(struct box *b, int x0, int y0, int x1, int y1)
{
	if (x0 < 0) x0 = 0;
	if (y0 < 0) y0 = 0;
	if (x1 > W) x1 = W;
	if (y1 > H) y1 = H;
	if (x1 <= x0 || y1 <= y0) return;
	if (b->x1 <= b->x0) { *b = (struct box){ x0, y0, x1, y1 }; return; }
	if (x0 < b->x0) b->x0 = x0;
	if (y0 < b->y0) b->y0 = y0;
	if (x1 > b->x1) b->x1 = x1;
	if (y1 > b->y1) b->y1 = y1;
}

static void fill(int x, int y, int w, int h, uint32_t c)
{
	for (int j = y; j < y + h && j < H; j++)
		for (int i = x; i < x + w && i < W; i++)
			if (i >= 0 && j >= 0) canvas[j * W + i] = c;
	grow(&stale[0], x, y, x + w, y + h); grow(&stale[1], x, y, x + w, y + h);
}

static void dot(int cx, int cy, int r, uint32_t c)
{
	for (int dy = -r; dy <= r; dy++)
		for (int dx = -r; dx <= r; dx++) {
			int x = cx + dx, y = cy + dy;
			if (x >= 0 && y >= 40 && x < W && y < H && dx * dx + dy * dy <= r * r) canvas[y * W + x] = c;
		}
	grow(&stale[0], cx - r, cy - r, cx + r + 1, cy + r + 1);
	grow(&stale[1], cx - r, cy - r, cx + r + 1, cy + r + 1);
}

static void on_input(void *ctx, int x, int y, int down, uint64_t ts)
{
	(void)ctx;
	inputs++;
	if (!down) { last_x = -1; return; }
	/* Pichhli jagah se is jagah tak chhote dots, taaki tez ungli pe bhi lakeer judi rahe. */
	int steps = 1;
	if (last_x >= 0) { int dx = abs(x - last_x), dy = abs(y - last_y); steps = (dx > dy ? dx : dy) / 4 + 1; }
	for (int i = 1; i <= steps; i++) {
		int px = last_x < 0 ? x : last_x + (x - last_x) * i / steps;
		int py = last_x < 0 ? y : last_y + (y - last_y) * i / steps;
		dot(px, py, 7, 0x00805ad5);
	}
	last_x = x; last_y = y;
	if (!pend_ts) pend_ts = ts;
	painted = 1;
}

int main(int argc, char **argv)
{
	const char *sock = NULL;
	for (int i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "--socket") && i + 1 < argc) sock = argv[++i];
		else { fprintf(stderr, "use: %s [--socket PATH]\n", argv[0]); return 2; }
	}
	struct zl_display d;
	if (zl_display_connect(&d, sock)) return 1;
	struct zl_surface s;
	int x = ((int)d.screen_w - W) / 2, y = ((int)d.screen_h - H) / 2;
	if (zl_surface_create(&d, &s, x, y, W, H)) { fprintf(stderr, "zl-display-demo: surface nahi bani\n"); return 1; }
	printf("zl-display-demo: screen %ux%u, surface %u (%dx%d) at %d,%d\n", d.screen_w, d.screen_h, s.id, W, H, x, y);

	fill(0, 0, W, H, 0x00f7fafc);            /* body */
	fill(0, 0, W, 40, 0x00553c9a);           /* title bar */
	fill(W - 30, 12, 16, 16, 0x00e53e3e);    /* close */
	painted = 1;

	struct zl_display_events ev = { .input = on_input };
	unsigned commits = 0;
	for (;;) {
		struct pollfd p = { d.fd, POLLIN, 0 };
		poll(&p, 1, 1000);
		if (zl_display_dispatch(&d, &s, &ev) < 0) break;     /* compositor band */
		if (!painted) continue;
		int b; uint32_t *px = zl_surface_buffer(&s, &b);
		if (!px) continue;                                     /* dono compositor ke paas: agli baar */
		struct box r = stale[b];
		for (int j = r.y0; j < r.y1; j++)                      /* sirf purana hissa canvas se */
			memcpy(px + (size_t)j * W + r.x0, canvas + (size_t)j * W + r.x0, (size_t)(r.x1 - r.x0) * 4);
		stale[b] = (struct box){0};
		zl_surface_commit(&d, &s, b, r.x0, r.y0, (uint32_t)(r.x1 - r.x0), (uint32_t)(r.y1 - r.y0), pend_ts);
		pend_ts = 0; painted = 0;
		if (commits++ == 0) { printf("zl-display-demo: pehla frame bheja\n"); fflush(stdout); }
	}
	printf("zl-display-demo: %d inputs, %u commits, %u frame_done\n", inputs, commits, s.frames_done);
	zl_display_close(&d, &s);
	return 0;
}
