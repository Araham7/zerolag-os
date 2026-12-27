/* frame-scheduler.c: "vblank - margin" tak sona, CLOCK_MONOTONIC absolute timer se. */
#define _GNU_SOURCE
#include "frame-scheduler.h"

#include <errno.h>
#include <time.h>

uint64_t zl_now_ns(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (uint64_t)t.tv_sec * 1000000000ull + (uint64_t)t.tv_nsec;
}

void zl_frame_sched_init(struct zl_frame_sched *s, uint64_t period_ns, uint64_t margin_ns)
{
	*s = (struct zl_frame_sched){ .period_ns = period_ns, .margin_ns = margin_ns };
	if (s->margin_ns >= period_ns) s->margin_ns = period_ns / 2;
}

void zl_frame_sched_flipped(struct zl_frame_sched *s, uint64_t ts_flip_ns)
{
	s->last_flip_ns = ts_flip_ns;
}

void zl_frame_sched_wait(struct zl_frame_sched *s)
{
	uint64_t now = zl_now_ns();
	if (!s->last_flip_ns) return;                 /* pehla frame: abhi koi vblank pata nahi */
	/* Agla vblank jo abhi aage hai (kabhi ek se zyada nikal gaye hon to aage ka). */
	uint64_t next = s->last_flip_ns + s->period_ns;
	while (next <= now) next += s->period_ns;
	s->target_vblank_ns = next;
	if (!s->margin_ns) return;
	uint64_t wake = next - s->margin_ns;
	if (wake <= now) {                            /* deadline ka hissa pehle hi chala gaya */
		s->late_wakeups++;
		return;
	}
	struct timespec t = { .tv_sec = (time_t)(wake / 1000000000ull), .tv_nsec = (long)(wake % 1000000000ull) };
	while (clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &t, NULL) == EINTR) {}
	uint64_t late = zl_now_ns() - wake;
	if (late > s->max_wake_late_ns) s->max_wake_late_ns = late;
}
