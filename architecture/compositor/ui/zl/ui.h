/* zl/ui.h: libzl-ui, ZeroLag OS ka apna chhota UI toolkit (C, koi library nahi).
 *
 * libzl-display ke upar: ek window, usme upar se neeche (column) widgets: label, button,
 * slider, toggle. Touch se chalte hain, sirf badla hissa dobara banta aur commit hota hai.
 *
 *   struct zl_ui ui; zl_ui_open(&ui, "Settings", 480, 720);
 *   struct zl_ui_widget *b = zl_ui_button(&ui, "Tap me", on_tap);
 *   zl_ui_run(&ui);   // compositor band hone tak
 */
#ifndef ZL_UI_H
#define ZL_UI_H

#include <stdint.h>

#include "zl/display.h"

#define ZL_UI_MAX_WIDGETS 32

enum zl_ui_kind { ZL_UI_LABEL, ZL_UI_BUTTON, ZL_UI_SLIDER, ZL_UI_TOGGLE };

struct zl_ui;
struct zl_ui_widget;
typedef void (*zl_ui_cb)(struct zl_ui *ui, struct zl_ui_widget *w);

struct zl_ui_widget {
	int kind, big;                 /* big = bada (title) font, sirf label */
	char text[64];
	int x, y, w, h;                /* window ke andar, layout tay karta hai */
	float value;                   /* slider: 0..1 */
	int on, pressed;               /* toggle on/off, button daba hua */
	zl_ui_cb cb;
	void *user;
};

struct zl_ui {
	struct zl_display d;
	struct zl_surface s;
	char title[48];
	uint32_t w, h;
	uint32_t *canvas;              /* window ki poori tasveer (app ke paas) */
	struct { int x0, y0, x1, y1; } stale[2];   /* har buffer mein canvas ka purana hissa */
	struct zl_ui_widget wg[ZL_UI_MAX_WIDGETS];
	int nw, active;                /* active = jis widget pe ungli neeche aayi (-1 = koi nahi) */
	uint64_t pend_ts;              /* sabse purana touch jiska jawab commit nahi hua */
	int dirty, running;
	unsigned commits, inputs;
};

int  zl_ui_open(struct zl_ui *ui, const char *title, uint32_t w, uint32_t h);
struct zl_ui_widget *zl_ui_label(struct zl_ui *ui, const char *text, int big);
struct zl_ui_widget *zl_ui_button(struct zl_ui *ui, const char *text, zl_ui_cb cb);
struct zl_ui_widget *zl_ui_slider(struct zl_ui *ui, const char *text, float value, zl_ui_cb cb);
struct zl_ui_widget *zl_ui_toggle(struct zl_ui *ui, const char *text, int on, zl_ui_cb cb);
void zl_ui_set_text(struct zl_ui *ui, struct zl_ui_widget *w, const char *fmt, ...);
/* Layout karo, har widget ki jagah print karo ("zl-ui: widget ..."), aur compositor band hone tak chalao. */
int  zl_ui_run(struct zl_ui *ui);
void zl_ui_close(struct zl_ui *ui);

#endif
