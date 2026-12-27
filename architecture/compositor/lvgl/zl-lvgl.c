/* zl-lvgl: LVGL (https://lvgl.io, MIT license, LVGL Kft) ko zl-display pe chalana.
 *
 * LVGL apni tasveer ek poori "canvas" mein banata hai (DIRECT mode: sirf badle hisse).
 * flush ke waqt hum wahi hisse zl-display ke khaali buffer mein copy karke commit karte hain,
 * aur compositor ka touch LVGL ke pointer input mein jaata hai. Demo screen zl-ui-demo jaisi hai
 * (Brightness slider, Wi-Fi switch, Tap me button), taaki dono toolkit ek hi test se jaanche jaayein.
 */
#define _GNU_SOURCE
#include "lvgl.h"
#include "zl/display.h"

#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define W 480
#define H 720

static struct zl_display d;
static struct zl_surface s;
static uint32_t *canvas;
static struct { int x0, y0, x1, y1; } stale[2];
static int dirty, commits, inputs, taps, got_input;
static int32_t ptr_x, ptr_y; static int ptr_down;
static uint64_t pend_ts;
static lv_obj_t *count_label, *slider, *sw, *btn;

static uint32_t tick_ms(void)
{
	struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t);
	return (uint32_t)(t.tv_sec * 1000 + t.tv_nsec / 1000000);
}

static void grow(int x0, int y0, int x1, int y1)
{
	for (int b = 0; b < 2; b++) {
		if (stale[b].x1 <= stale[b].x0) { stale[b].x0 = x0; stale[b].y0 = y0; stale[b].x1 = x1; stale[b].y1 = y1; continue; }
		if (x0 < stale[b].x0) stale[b].x0 = x0;
		if (y0 < stale[b].y0) stale[b].y0 = y0;
		if (x1 > stale[b].x1) stale[b].x1 = x1;
		if (y1 > stale[b].y1) stale[b].y1 = y1;
	}
}

/* LVGL ne canvas mein ek hissa bana diya: yaad rakho; aakhri hissa ho to commit. */
static void flush_cb(lv_display_t *disp, const lv_area_t *a, uint8_t *px)
{
	(void)px;   /* DIRECT mode: px canvas hi hai */
	grow(a->x1, a->y1, a->x2 + 1, a->y2 + 1);
	dirty = 1;
	lv_display_flush_ready(disp);
}

static void commit_if_dirty(void)
{
	if (!dirty) return;
	int b; uint32_t *px = zl_surface_buffer(&s, &b);
	if (!px) return;                                    /* dono compositor ke paas: agli baar */
	int x0 = stale[b].x0, y0 = stale[b].y0, x1 = stale[b].x1, y1 = stale[b].y1;
	for (int j = y0; j < y1; j++) memcpy(px + (size_t)j * W + x0, canvas + (size_t)j * W + x0, (size_t)(x1 - x0) * 4);
	stale[b].x0 = stale[b].x1 = 0;
	dirty = 0;
	zl_surface_commit(&d, &s, b, x0, y0, (uint32_t)(x1 - x0), (uint32_t)(y1 - y0), pend_ts);
	pend_ts = 0;
	if (commits++ == 0) { printf("zl-lvgl: pehla frame bheja\n"); fflush(stdout); }
}

static void read_cb(lv_indev_t *indev, lv_indev_data_t *data)
{
	(void)indev;
	data->point.x = ptr_x; data->point.y = ptr_y;
	data->state = ptr_down ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
}

static void on_input(void *ctx, int x, int y, int down, uint64_t ts)
{
	(void)ctx;
	inputs++;
	ptr_x = x; ptr_y = y; ptr_down = down;
	if (!pend_ts) pend_ts = ts;
	lv_indev_read(lv_indev_get_next(NULL));             /* turant LVGL ko do, timer ka intezaar nahi */
	got_input = 1;
}

static void on_tap(lv_event_t *e)
{
	(void)e;
	taps++;
	lv_label_set_text_fmt(count_label, "Taps: %d", taps);
	printf("zl-lvgl: taps %d\n", taps);
}

static void on_switch(lv_event_t *e)
{
	lv_obj_t *o = lv_event_get_target(e);
	printf("zl-lvgl: wifi %s\n", lv_obj_has_state(o, LV_STATE_CHECKED) ? "on" : "off");
}

static void on_slider(lv_event_t *e)
{
	lv_obj_t *label = lv_event_get_user_data(e);
	lv_label_set_text_fmt(label, "Brightness  %d%%", (int)lv_slider_get_value(lv_event_get_target(e)));
}

/* send-input.py ka "ui" mode zl-ui jaisi lines padhta hai; LVGL ke widgets ki jagah usi
 * format mein, taaki test wahi raho: slider = track (x+14 .. x+w-14, y+40), toggle = x+w-30. */
static void print_widgets(void)
{
	lv_area_t a;
	lv_obj_get_coords(slider, &a);
	int cy = (a.y1 + a.y2) / 2;
	printf("zl-ui: widget 1 slider \"Brightness\" at %d %d %d %d\n", s.x + a.x1 - 14, s.y + cy - 40, (int)(a.x2 - a.x1 + 1) + 28, 58);
	lv_obj_get_coords(sw, &a);
	int sx = (a.x1 + a.x2) / 2, sy = (a.y1 + a.y2) / 2;
	printf("zl-ui: widget 2 toggle \"Wi-Fi\" at %d %d %d %d\n", s.x + sx + 30 - 60, s.y + sy - 30, 60, 60);
	lv_obj_get_coords(btn, &a);
	printf("zl-ui: widget 3 button \"Tap me\" at %d %d %d %d\n", s.x + a.x1, s.y + a.y1, (int)(a.x2 - a.x1 + 1), (int)(a.y2 - a.y1 + 1));
	fflush(stdout);
}

int main(void)
{
	if (zl_display_connect(&d, NULL) || zl_surface_create(&d, &s, ((int)d.screen_w - W) / 2, ((int)d.screen_h - H) / 2, W, H)) {
		fprintf(stderr, "zl-lvgl: compositor se nahi juda\n"); return 1;
	}
	canvas = calloc((size_t)W * H, 4);
	if (!canvas) return 1;

	lv_init();
	lv_tick_set_cb(tick_ms);
	lv_display_t *disp = lv_display_create(W, H);
	lv_display_set_color_format(disp, LV_COLOR_FORMAT_XRGB8888);
	lv_display_set_buffers(disp, canvas, NULL, W * H * 4, LV_DISPLAY_RENDER_MODE_DIRECT);
	lv_display_set_flush_cb(disp, flush_cb);
	lv_indev_t *indev = lv_indev_create();
	lv_indev_set_type(indev, LV_INDEV_TYPE_POINTER);
	lv_indev_set_read_cb(indev, read_cb);

	/* Screen: upar se neeche, zl-ui-demo jaisi. */
	lv_obj_t *scr = lv_screen_active();
	lv_obj_set_flex_flow(scr, LV_FLEX_FLOW_COLUMN);
	lv_obj_set_style_pad_all(scr, 24, 0);
	lv_obj_set_style_pad_row(scr, 18, 0);
	lv_obj_t *title = lv_label_create(scr);
	lv_label_set_text(title, "ZeroLag OS  (LVGL)");
	lv_obj_set_style_text_font(title, &lv_font_montserrat_28, 0);
	lv_obj_t *blabel = lv_label_create(scr);
	lv_label_set_text(blabel, "Brightness  50%");
	slider = lv_slider_create(scr);
	lv_obj_set_width(slider, lv_pct(95));
	lv_slider_set_value(slider, 50, LV_ANIM_OFF);
	lv_obj_add_event_cb(slider, on_slider, LV_EVENT_VALUE_CHANGED, blabel);
	btn = lv_button_create(scr);
	lv_obj_set_size(btn, lv_pct(100), 56);
	lv_obj_t *bl = lv_label_create(btn); lv_label_set_text(bl, "Tap me"); lv_obj_center(bl);
	lv_obj_add_event_cb(btn, on_tap, LV_EVENT_CLICKED, NULL);
	lv_obj_t *row = lv_obj_create(scr);
	lv_obj_set_size(row, lv_pct(100), 70);
	lv_obj_set_scrollable(row, false);
	lv_obj_t *wl = lv_label_create(row); lv_label_set_text(wl, "Wi-Fi"); lv_obj_align(wl, LV_ALIGN_LEFT_MID, 0, 0);
	sw = lv_switch_create(row);
	lv_obj_align(sw, LV_ALIGN_RIGHT_MID, 0, 0);
	lv_obj_add_event_cb(sw, on_switch, LV_EVENT_VALUE_CHANGED, NULL);
	count_label = lv_label_create(scr);
	lv_label_set_text(count_label, "Taps: 0");

	lv_obj_update_layout(scr);
	print_widgets();

	struct zl_display_events ev = { .input = on_input };
	for (;;) {
		uint32_t wait = lv_timer_handler();
		commit_if_dirty();
		struct pollfd p = { d.fd, POLLIN, 0 };
		poll(&p, 1, wait > 100 ? 100 : (int)wait);
		if (zl_display_dispatch(&d, &s, &ev) < 0) break;
		/* Touch aaya: LVGL ke 33 ms refresh timer ka intezaar mat karo, abhi banao aur bhejo. */
		if (got_input) { got_input = 0; lv_refr_now(NULL); commit_if_dirty(); }
	}
	printf("zl-lvgl: final taps %d, brightness %d%%, wifi %s, inputs %d, commits %d\n", taps,
	       (int)lv_slider_get_value(slider), lv_obj_has_state(sw, LV_STATE_CHECKED) ? "on" : "off", inputs, commits);
	zl_display_close(&d, &s);
	return 0;
}
