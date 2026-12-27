/* input.c: evdev se pointer/touch padhna. Seedhe kernel ke ioctl, koi libinput nahi. */
#define _GNU_SOURCE
#include "input.h"

#include <errno.h>
#include <fcntl.h>
#include <linux/input.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define BITS_LONG (8 * sizeof(long))
#define TEST_BIT(b, a) (((a)[(b) / BITS_LONG] >> ((b) % BITS_LONG)) & 1)

static int scale(int v, int lo, int hi, uint32_t size)
{
	if (hi <= lo) return 0;
	if (v < lo) v = lo;
	if (v > hi) v = hi;
	return (int)((int64_t)(v - lo) * (size - 1) / (hi - lo));
}

int zl_input_open(struct zl_input *in, uint32_t screen_w, uint32_t screen_h)
{
	memset(in, 0, sizeof *in);
	in->screen_w = screen_w; in->screen_h = screen_h;
	in->ptr.x = (int)screen_w / 2; in->ptr.y = (int)screen_h / 2;
	for (int n = 0; n < 32 && in->ndev < ZL_INPUT_MAX_DEV; n++) {
		char path[32];
		snprintf(path, sizeof path, "/dev/input/event%d", n);
		int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
		if (fd < 0) continue;
		unsigned long ev[1] = {0}, abs[(ABS_MAX + BITS_LONG) / BITS_LONG] = {0},
		              rel[(REL_MAX + BITS_LONG) / BITS_LONG] = {0};
		ioctl(fd, EVIOCGBIT(0, sizeof ev), ev);
		ioctl(fd, EVIOCGBIT(EV_ABS, sizeof abs), abs);
		ioctl(fd, EVIOCGBIT(EV_REL, sizeof rel), rel);
		struct zl_input_dev *d = &in->dev[in->ndev];
		int ax = -1, ay = -1;
		if (TEST_BIT(EV_ABS, ev) && TEST_BIT(ABS_MT_POSITION_X, abs) && TEST_BIT(ABS_MT_POSITION_Y, abs)) {
			d->kind = ZL_INPUT_TOUCH; ax = ABS_MT_POSITION_X; ay = ABS_MT_POSITION_Y;
		} else if (TEST_BIT(EV_ABS, ev) && TEST_BIT(ABS_X, abs) && TEST_BIT(ABS_Y, abs)) {
			d->kind = ZL_INPUT_ABS; ax = ABS_X; ay = ABS_Y;
		} else if (TEST_BIT(EV_REL, ev) && TEST_BIT(REL_X, rel) && TEST_BIT(REL_Y, rel)) {
			d->kind = ZL_INPUT_REL;
		} else { close(fd); continue; }          /* keyboard waghera: abhi nahi chahiye */
		if (ax >= 0) {
			struct input_absinfo ix, iy;
			if (ioctl(fd, EVIOCGABS(ax), &ix) || ioctl(fd, EVIOCGABS(ay), &iy)) { close(fd); continue; }
			d->min_x = ix.minimum; d->max_x = ix.maximum; d->min_y = iy.minimum; d->max_y = iy.maximum;
		}
		/* Event time DRM ke flip time wale clock (CLOCK_MONOTONIC) mein chahiye. */
		int clk = CLOCK_MONOTONIC;
		if (ioctl(fd, EVIOCSCLOCKID, &clk))
			fprintf(stderr, "zl-input: %s pe CLOCK_MONOTONIC set nahi hua: %s\n", path, strerror(errno));
		ioctl(fd, EVIOCGNAME(sizeof d->name), d->name);
		d->fd = fd;
		in->ndev++;
		printf("zl-input: %s \"%s\" %s\n", path, d->name,
		       d->kind == ZL_INPUT_TOUCH ? "touch" : d->kind == ZL_INPUT_ABS ? "absolute pointer" : "mouse");
	}
	return in->ndev;
}

int zl_input_fd(const struct zl_input *in, int i) { return in->dev[i].fd; }

static void syn(struct zl_input *in, uint64_t ts)
{
	if (!in->pend_have) return;
	struct zl_pointer *p = &in->ptr;
	p->x = in->pend_x; p->y = in->pend_y; p->down = in->pend_down;
	if (!p->moved) p->ts_ns = ts;            /* sabse purana jo abhi screen pe nahi aaya */
	p->last_ts_ns = ts;
	p->moved = 1; p->reports++;
	in->pend_have = 0;
	if (in->on_report) in->on_report(in->on_report_ctx, p);
}

void zl_input_read(struct zl_input *in)
{
	for (int i = 0; i < in->ndev; i++) {
		struct zl_input_dev *d = &in->dev[i];
		struct input_event ev[64];
		for (;;) {
			ssize_t n = read(d->fd, ev, sizeof ev);
			if (n <= 0) break;                       /* EAGAIN: abhi aur kuch nahi */
			for (size_t k = 0; k < (size_t)n / sizeof ev[0]; k++) {
				struct input_event *e = &ev[k];
				uint64_t ts = (uint64_t)e->input_event_sec * 1000000000ull + (uint64_t)e->input_event_usec * 1000ull;
				if (!in->pend_have) {
					in->pend_x = in->ptr.x; in->pend_y = in->ptr.y; in->pend_down = in->ptr.down;
				}
				switch (e->type) {
				case EV_ABS:
					if (e->code == ABS_MT_SLOT) { d->slot = e->value; break; }
					if (d->kind == ZL_INPUT_TOUCH && d->slot != 0) break;
					if (e->code == ABS_MT_TRACKING_ID) { in->pend_down = e->value >= 0; in->pend_have = 1; }
					else if (e->code == ABS_X || e->code == ABS_MT_POSITION_X) {
						in->pend_x = scale(e->value, d->min_x, d->max_x, in->screen_w); in->pend_have = 1;
					} else if (e->code == ABS_Y || e->code == ABS_MT_POSITION_Y) {
						in->pend_y = scale(e->value, d->min_y, d->max_y, in->screen_h); in->pend_have = 1;
					}
					break;
				case EV_REL:
					if (e->code == REL_X) { in->pend_x += e->value; in->pend_have = 1; }
					else if (e->code == REL_Y) { in->pend_y += e->value; in->pend_have = 1; }
					if (in->pend_x < 0) in->pend_x = 0;
					if (in->pend_y < 0) in->pend_y = 0;
					if (in->pend_x >= (int)in->screen_w) in->pend_x = (int)in->screen_w - 1;
					if (in->pend_y >= (int)in->screen_h) in->pend_y = (int)in->screen_h - 1;
					break;
				case EV_KEY:
					if (e->code == BTN_LEFT || e->code == BTN_TOUCH) { in->pend_down = e->value != 0; in->pend_have = 1; }
					break;
				case EV_SYN:
					if (e->code == SYN_REPORT) syn(in, ts);
					break;
				}
			}
		}
	}
}

void zl_input_close(struct zl_input *in)
{
	for (int i = 0; i < in->ndev; i++) close(in->dev[i].fd);
	in->ndev = 0;
}
