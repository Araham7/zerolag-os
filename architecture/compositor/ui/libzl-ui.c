/* libzl-ui.c: zl-ui toolkit v0. Text (bitmap alpha font), rounded box, button, slider,
 * toggle, column layout, touch hit-test, aur damage ke saath commit. Sab CPU pe. */
#define _GNU_SOURCE
#include "zl/ui.h"

#include "font-text.h"
#include "font-title.h"

#include <poll.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Rang (XRGB8888) */
#define C_BG       0x00f1f5f9
#define C_BAR      0x001e3a5f
#define C_TEXT     0x001a202c
#define C_MUTED    0x00718096
#define C_ACCENT   0x003182ce
#define C_ACCENT_D 0x002257a0
#define C_TRACK    0x00cbd5e0
#define C_WHITE    0x00ffffff

#define PAD 24
#define GAP 16
#define BAR_H 64

/* ---------- canvas pe likhna ---------- */

static void stale_add(struct zl_ui *ui, int x0, int y0, int x1, int y1)
{
	if (x0 < 0) x0 = 0;
	if (y0 < 0) y0 = 0;
	if (x1 > (int)ui->w) x1 = (int)ui->w;
	if (y1 > (int)ui->h) y1 = (int)ui->h;
	if (x1 <= x0 || y1 <= y0) return;
	for (int b = 0; b < 2; b++) {
		if (ui->stale[b].x1 <= ui->stale[b].x0) { ui->stale[b].x0 = x0; ui->stale[b].y0 = y0; ui->stale[b].x1 = x1; ui->stale[b].y1 = y1; continue; }
		if (x0 < ui->stale[b].x0) ui->stale[b].x0 = x0;
		if (y0 < ui->stale[b].y0) ui->stale[b].y0 = y0;
		if (x1 > ui->stale[b].x1) ui->stale[b].x1 = x1;
		if (y1 > ui->stale[b].y1) ui->stale[b].y1 = y1;
	}
	ui->dirty = 1;
}

static void put(struct zl_ui *ui, int x, int y, uint32_t c)
{
	if (x >= 0 && y >= 0 && x < (int)ui->w && y < (int)ui->h) ui->canvas[(size_t)y * ui->w + x] = c;
}

static uint32_t blend(uint32_t dst, uint32_t src, unsigned a)
{
	uint32_t r = (((src >> 16) & 255) * a + ((dst >> 16) & 255) * (255 - a)) / 255;
	uint32_t g = (((src >> 8) & 255) * a + ((dst >> 8) & 255) * (255 - a)) / 255;
	uint32_t b = ((src & 255) * a + (dst & 255) * (255 - a)) / 255;
	return r << 16 | g << 8 | b;
}

static void rect(struct zl_ui *ui, int x, int y, int w, int h, uint32_t c)
{
	for (int j = y; j < y + h; j++) for (int i = x; i < x + w; i++) put(ui, i, j, c);
}

/* Gol kone wala dabba (kone ki golai radius r). */
static void rbox(struct zl_ui *ui, int x, int y, int w, int h, int r, uint32_t c)
{
	for (int j = 0; j < h; j++)
		for (int i = 0; i < w; i++) {
			int cx = i < r ? r - i : (i >= w - r ? i - (w - r - 1) : 0);
			int cy = j < r ? r - j : (j >= h - r ? j - (h - r - 1) : 0);
			if (cx * cx + cy * cy <= r * r) put(ui, x + i, y + j, c);
		}
}

static void disc(struct zl_ui *ui, int cx, int cy, int r, uint32_t c)
{
	for (int dy = -r; dy <= r; dy++)
		for (int dx = -r; dx <= r; dx++)
			if (dx * dx + dy * dy <= r * r) put(ui, cx + dx, cy + dy, c);
}

static int text_w(const char *s, int big) { return (int)strlen(s) * (big ? ZL_FONT_TITLE_W : ZL_FONT_TEXT_W); }
static int text_h(int big) { return big ? ZL_FONT_TITLE_H : ZL_FONT_TEXT_H; }

/* Text: har glyph ka alpha background ke saath milao (antialiased). */
static void text(struct zl_ui *ui, int x, int y, const char *s, int big, uint32_t c)
{
	int gw = big ? ZL_FONT_TITLE_W : ZL_FONT_TEXT_W, gh = text_h(big);
	for (; *s; s++, x += gw) {
		int ch = (unsigned char)*s;
		if (ch < 32 || ch > 126) ch = '?';
		for (int j = 0; j < gh; j++)
			for (int i = 0; i < gw; i++) {
				unsigned a = big ? zl_font_title[ch - 32][j][i] : zl_font_text[ch - 32][j][i];
				int px = x + i, py = y + j;
				if (!a || px < 0 || py < 0 || px >= (int)ui->w || py >= (int)ui->h) continue;
				uint32_t *d = &ui->canvas[(size_t)py * ui->w + px];
				*d = blend(*d, c, a);
			}
	}
}

/* ---------- widgets ---------- */

static struct zl_ui_widget *add(struct zl_ui *ui, int kind, const char *t)
{
	if (ui->nw >= ZL_UI_MAX_WIDGETS) return NULL;
	struct zl_ui_widget *w = &ui->wg[ui->nw++];
	memset(w, 0, sizeof *w);
	w->kind = kind;
	snprintf(w->text, sizeof w->text, "%s", t);
	return w;
}

struct zl_ui_widget *zl_ui_label(struct zl_ui *ui, const char *t, int big)
{ struct zl_ui_widget *w = add(ui, ZL_UI_LABEL, t); if (w) w->big = big; return w; }
struct zl_ui_widget *zl_ui_button(struct zl_ui *ui, const char *t, zl_ui_cb cb)
{ struct zl_ui_widget *w = add(ui, ZL_UI_BUTTON, t); if (w) w->cb = cb; return w; }
struct zl_ui_widget *zl_ui_slider(struct zl_ui *ui, const char *t, float v, zl_ui_cb cb)
{ struct zl_ui_widget *w = add(ui, ZL_UI_SLIDER, t); if (w) { w->cb = cb; w->value = v; } return w; }
struct zl_ui_widget *zl_ui_toggle(struct zl_ui *ui, const char *t, int on, zl_ui_cb cb)
{ struct zl_ui_widget *w = add(ui, ZL_UI_TOGGLE, t); if (w) { w->cb = cb; w->on = on; } return w; }

static void draw_widget(struct zl_ui *ui, struct zl_ui_widget *w)
{
	rect(ui, w->x, w->y, w->w, w->h, C_BG);                       /* pehle apni jagah saaf */
	int th = text_h(w->big);
	switch (w->kind) {
	case ZL_UI_LABEL:
		text(ui, w->x, w->y + (w->h - th) / 2, w->text, w->big, w->big ? C_TEXT : C_MUTED);
		break;
	case ZL_UI_BUTTON:
		rbox(ui, w->x, w->y, w->w, w->h, 14, w->pressed ? C_ACCENT_D : C_ACCENT);
		text(ui, w->x + (w->w - text_w(w->text, 0)) / 2, w->y + (w->h - th) / 2, w->text, 0, C_WHITE);
		break;
	case ZL_UI_SLIDER: {
		char t[80]; snprintf(t, sizeof t, "%s  %d%%", w->text, (int)(w->value * 100 + 0.5f));
		text(ui, w->x, w->y, t, 0, C_TEXT);
		int ty = w->y + th + 18, kx = w->x + 14 + (int)(w->value * (float)(w->w - 28));
		rbox(ui, w->x + 14, ty - 3, w->w - 28, 6, 3, C_TRACK);
		rbox(ui, w->x + 14, ty - 3, kx - (w->x + 14) + 1, 6, 3, C_ACCENT);
		disc(ui, kx, ty, 13, w->pressed ? C_ACCENT_D : C_ACCENT);
		disc(ui, kx, ty, 6, C_WHITE);
		break;
	}
	case ZL_UI_TOGGLE: {
		text(ui, w->x, w->y + (w->h - th) / 2, w->text, 0, C_TEXT);
		int sw = 60, sh = 32, sx = w->x + w->w - sw, sy = w->y + (w->h - sh) / 2;
		rbox(ui, sx, sy, sw, sh, sh / 2, w->on ? C_ACCENT : C_TRACK);
		disc(ui, w->on ? sx + sw - sh / 2 : sx + sh / 2, sy + sh / 2, sh / 2 - 4, C_WHITE);
		break;
	}
	}
	stale_add(ui, w->x, w->y, w->x + w->w, w->y + w->h);
}

void zl_ui_set_text(struct zl_ui *ui, struct zl_ui_widget *w, const char *fmt, ...)
{
	va_list ap; va_start(ap, fmt);
	vsnprintf(w->text, sizeof w->text, fmt, ap);
	va_end(ap);
	if (ui->running) draw_widget(ui, w);
}

/* ---------- touch ---------- */

static int hit(const struct zl_ui_widget *w, int x, int y)
{
	return w->kind != ZL_UI_LABEL && x >= w->x && y >= w->y - 8 && x < w->x + w->w && y < w->y + w->h + 8;
}

static void slider_set(struct zl_ui *ui, struct zl_ui_widget *w, int x)
{
	float v = (float)(x - (w->x + 14)) / (float)(w->w - 28);
	if (v < 0) v = 0;
	if (v > 1) v = 1;
	if (v == w->value) return;
	w->value = v;
	draw_widget(ui, w);
	if (w->cb) w->cb(ui, w);
}

static void on_input(void *ctx, int x, int y, int down, uint64_t ts)
{
	struct zl_ui *ui = ctx;
	ui->inputs++;
	if (down && ui->active < 0) {                                  /* ungli neeche aayi */
		for (int i = 0; i < ui->nw; i++) if (hit(&ui->wg[i], x, y)) { ui->active = i; break; }
		if (ui->active >= 0) {
			struct zl_ui_widget *w = &ui->wg[ui->active];
			if (w->kind == ZL_UI_BUTTON) { w->pressed = 1; draw_widget(ui, w); }
			if (w->kind == ZL_UI_SLIDER) { w->pressed = 1; draw_widget(ui, w); slider_set(ui, w, x); }
		}
	} else if (down && ui->active >= 0) {                          /* ungli chal rahi */
		struct zl_ui_widget *w = &ui->wg[ui->active];
		if (w->kind == ZL_UI_SLIDER) slider_set(ui, w, x);
		if (w->kind == ZL_UI_BUTTON && w->pressed != hit(w, x, y)) { w->pressed = hit(w, x, y); draw_widget(ui, w); }
	} else if (!down && ui->active >= 0) {                         /* ungli uthi */
		struct zl_ui_widget *w = &ui->wg[ui->active];
		ui->active = -1;
		if (w->kind == ZL_UI_BUTTON) {
			int click = w->pressed;
			w->pressed = 0; draw_widget(ui, w);
			if (click && w->cb) w->cb(ui, w);
		} else if (w->kind == ZL_UI_SLIDER) {
			w->pressed = 0; draw_widget(ui, w);
		} else if (w->kind == ZL_UI_TOGGLE && hit(w, x, y)) {
			w->on = !w->on; draw_widget(ui, w);
			if (w->cb) w->cb(ui, w);
		}
	}
	if (ui->dirty && !ui->pend_ts) ui->pend_ts = ts;   /* agla commit is touch ka jawab hai */
}

/* ---------- window ---------- */

int zl_ui_open(struct zl_ui *ui, const char *title, uint32_t w, uint32_t h)
{
	memset(ui, 0, sizeof *ui);
	ui->active = -1;
	snprintf(ui->title, sizeof ui->title, "%s", title);
	if (zl_display_connect(&ui->d, NULL)) return -1;
	if (w > ui->d.screen_w) w = ui->d.screen_w;
	if (h > ui->d.screen_h) h = ui->d.screen_h;
	ui->w = w; ui->h = h;
	ui->canvas = calloc((size_t)w * h, 4);
	if (!ui->canvas) return -1;
	return zl_surface_create(&ui->d, &ui->s, ((int)ui->d.screen_w - (int)w) / 2, ((int)ui->d.screen_h - (int)h) / 2, w, h);
}

static void layout_and_draw(struct zl_ui *ui)
{
	rect(ui, 0, 0, (int)ui->w, (int)ui->h, C_BG);
	rect(ui, 0, 0, (int)ui->w, BAR_H, C_BAR);
	text(ui, PAD, (BAR_H - ZL_FONT_TITLE_H) / 2, ui->title, 1, C_WHITE);
	stale_add(ui, 0, 0, (int)ui->w, (int)ui->h);
	int y = BAR_H + PAD;
	for (int i = 0; i < ui->nw; i++) {
		struct zl_ui_widget *w = &ui->wg[i];
		w->x = PAD; w->w = (int)ui->w - 2 * PAD;
		w->h = w->kind == ZL_UI_LABEL ? text_h(w->big) + 8 : w->kind == ZL_UI_SLIDER ? text_h(0) + 36 : 56;
		w->y = y;
		y += w->h + GAP;
		draw_widget(ui, w);
		static const char *kinds[] = { "label", "button", "slider", "toggle" };
		/* Test aur debugging ke liye: widget screen pe kahan hai. */
		printf("zl-ui: widget %d %s \"%s\" at %d %d %d %d\n", i, kinds[w->kind], w->text,
		       ui->s.x + w->x, ui->s.y + w->y, w->w, w->h);
	}
	fflush(stdout);
}

int zl_ui_run(struct zl_ui *ui)
{
	ui->running = 1;
	layout_and_draw(ui);
	struct zl_display_events ev = { .input = on_input, .ctx = ui };
	for (;;) {
		struct pollfd p = { ui->d.fd, POLLIN, 0 };
		poll(&p, 1, 1000);
		if (zl_display_dispatch(&ui->d, &ui->s, &ev) < 0) break;      /* compositor band */
		if (!ui->dirty) continue;
		int b; uint32_t *px = zl_surface_buffer(&ui->s, &b);
		if (!px) continue;
		int x0 = ui->stale[b].x0, y0 = ui->stale[b].y0, x1 = ui->stale[b].x1, y1 = ui->stale[b].y1;
		for (int j = y0; j < y1; j++)
			memcpy(px + (size_t)j * ui->w + x0, ui->canvas + (size_t)j * ui->w + x0, (size_t)(x1 - x0) * 4);
		ui->stale[b].x0 = ui->stale[b].x1 = 0;
		ui->dirty = 0;     /* doosre buffer ka purana hissa stale[] mein yaad hai, agli baar copy hoga */
		zl_surface_commit(&ui->d, &ui->s, b, x0, y0, (uint32_t)(x1 - x0), (uint32_t)(y1 - y0), ui->pend_ts);
		if (ui->commits++ == 0) { printf("zl-ui: pehla frame bheja\n"); fflush(stdout); }
		ui->pend_ts = 0;
	}
	ui->running = 0;
	return 0;
}

void zl_ui_close(struct zl_ui *ui)
{
	zl_display_close(&ui->d, &ui->s);
	free(ui->canvas);
}
