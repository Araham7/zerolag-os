/* input.h: zl-compositor ka input hissa (evdev, bina libinput).
 *
 * /dev/input/event* mein se pointer jaisi devices kholta hai: touch screen
 * (ABS_MT_POSITION_X/Y), tablet ya absolute mouse (ABS_X/Y), aur relative
 * mouse (REL_X/Y). Har event ka kernel timestamp CLOCK_MONOTONIC mein aata hai,
 * wahi clock jo DRM ke flip event ka hai, taaki touch se flip tak ka time
 * seedha ghata ke nikle.
 */
#ifndef ZL_INPUT_H
#define ZL_INPUT_H

#include <stdint.h>

#define ZL_INPUT_MAX_DEV 8

struct zl_input_dev {
	int fd;
	int kind;                  /* ZL_INPUT_TOUCH, ZL_INPUT_ABS, ZL_INPUT_REL */
	int min_x, max_x, min_y, max_y;
	int slot;                  /* multitouch: abhi kaunsa slot (sirf slot 0 = pehli ungli use hoti hai) */
	char name[64];
};

enum { ZL_INPUT_TOUCH = 1, ZL_INPUT_ABS = 2, ZL_INPUT_REL = 3 };

/* Ek "frame" ka input: SYN_REPORT tak jo badla. */
struct zl_pointer {
	int x, y;                  /* screen pixel mein */
	int down;                  /* ungli screen pe / button daba hua */
	uint64_t ts_ns;            /* sabse purane bina-dikhaye event ka kernel time */
	uint64_t last_ts_ns;       /* sabse naye SYN_REPORT ka kernel time */
	int moved;                 /* pichhli baar padhne ke baad koi naya SYN_REPORT aaya */
	unsigned reports;          /* kul SYN_REPORT gine */
};

struct zl_input {
	struct zl_input_dev dev[ZL_INPUT_MAX_DEV];
	int ndev;
	uint32_t screen_w, screen_h;
	struct zl_pointer ptr;
	/* SYN_REPORT tak ke beech ki halat */
	int pend_x, pend_y, pend_down, pend_have;
	uint64_t pend_ts;
	/* Har SYN_REPORT pe bulaya jata hai (NULL = nahi), jaise app ko turant touch bhejna. */
	void (*on_report)(void *ctx, const struct zl_pointer *p);
	void *on_report_ctx;
};

/* /dev/input/event0..31 dekh ke pointer devices kholta hai. Kitni khuli wo lautata hai. */
int zl_input_open(struct zl_input *in, uint32_t screen_w, uint32_t screen_h);

/* Har device ka fd (poll ke liye). */
int zl_input_fd(const struct zl_input *in, int i);

/* Jo events aa chuke hain sab padho (non-blocking) aur in->ptr update karo. */
void zl_input_read(struct zl_input *in);

void zl_input_close(struct zl_input *in);

#endif
