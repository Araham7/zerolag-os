/* zl/display.h: libzl-display, apps ke liye zl-compositor se judne ki chhoti library.
 *
 *   struct zl_display d; zl_display_connect(&d, NULL);
 *   struct zl_surface s; zl_surface_create(&d, &s, x, y, w, h);
 *   int b; uint32_t *px = zl_surface_buffer(&s, &b);   // khaali buffer, isme likho
 *   zl_surface_commit(&d, &s, b, dx, dy, dw, dh, input_ts);
 *   zl_display_dispatch(&d, &s, &cb);                   // INPUT, FRAME_DONE, RELEASE
 */
#ifndef ZL_DISPLAY_H
#define ZL_DISPLAY_H

#include <stddef.h>
#include <stdint.h>

struct zl_display { int fd; uint32_t screen_w, screen_h; uint64_t period_ns; };

struct zl_surface {
	uint32_t id, w, h, stride;          /* stride bytes mein */
	int32_t x, y;
	struct { uint32_t *px; int fd; size_t size; int busy; } buf[2];
	unsigned frames_done;
	uint64_t last_flip_ns;
};

struct zl_display_events {
	void (*input)(void *ctx, int x, int y, int down, uint64_t ts_ns);   /* surface coordinates */
	void (*frame_done)(void *ctx, uint64_t ts_flip_ns);
	void *ctx;
};

/* path NULL = env ZL_DISPLAY_SOCKET ya /run/zl/display.sock. 0 = theek. */
int  zl_display_connect(struct zl_display *d, const char *path);
int  zl_surface_create(struct zl_display *d, struct zl_surface *s, int x, int y, uint32_t w, uint32_t h);
/* Khaali (compositor ke paas nahi) buffer, ya NULL agar dono abhi compositor ke paas hain. */
uint32_t *zl_surface_buffer(struct zl_surface *s, int *idx);
int  zl_surface_commit(struct zl_display *d, struct zl_surface *s, int idx,
                       int dx, int dy, uint32_t dw, uint32_t dh, uint64_t input_ts_ns);
/* Jo messages aa chuke hain unhe padho (non-blocking). -1 = compositor chala gaya.
 * s NULL ho sakta hai (abhi surface nahi bani): tab sirf INPUT callback. */
int  zl_display_dispatch(struct zl_display *d, struct zl_surface *s, const struct zl_display_events *ev);
void zl_display_close(struct zl_display *d, struct zl_surface *s);

#endif
