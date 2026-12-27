/* zl-ui-demo: zl-ui toolkit ka pehla app, ek chhoti "Settings" screen. */
#include "zl/ui.h"

#include <stdio.h>

static struct zl_ui_widget *count_label;
static int taps;

static void on_tap(struct zl_ui *ui, struct zl_ui_widget *w)
{
	(void)w;
	taps++;
	zl_ui_set_text(ui, count_label, "Taps: %d", taps);
	printf("zl-ui-demo: taps %d\n", taps);
}

static void on_brightness(struct zl_ui *ui, struct zl_ui_widget *w)
{
	(void)ui; (void)w;   /* har chhote badlaav pe print nahi, aakhir mein value */
}

static void on_wifi(struct zl_ui *ui, struct zl_ui_widget *w)
{
	(void)ui;
	printf("zl-ui-demo: wifi %s\n", w->on ? "on" : "off");
}

int main(void)
{
	struct zl_ui ui;
	if (zl_ui_open(&ui, "ZeroLag OS", 480, 720)) { fprintf(stderr, "zl-ui-demo: compositor se nahi juda\n"); return 1; }
	zl_ui_label(&ui, "Settings", 1);
	struct zl_ui_widget *bright = zl_ui_slider(&ui, "Brightness", 0.5f, on_brightness);
	zl_ui_toggle(&ui, "Wi-Fi", 0, on_wifi);
	zl_ui_button(&ui, "Tap me", on_tap);
	count_label = zl_ui_label(&ui, "Taps: 0", 0);
	zl_ui_label(&ui, "zl-ui v0: apna toolkit, bina library", 0);
	zl_ui_run(&ui);
	printf("zl-ui-demo: final taps %d, brightness %d%%, inputs %u, commits %u\n",
	       taps, (int)(bright->value * 100 + 0.5f), ui.inputs, ui.commits);
	zl_ui_close(&ui);
	return 0;
}
