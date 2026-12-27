/* frame-scheduler.h: frame kab banana hai, ye tay karta hai.
 *
 * Agla vblank = pichhle flip ka kernel timestamp + refresh period.
 * Compositor "vblank - margin" tak sota hai, phir sabse taaza input padh ke
 * frame banata hai aur commit karta hai. margin = 0 matlab purana tareeka
 * (flip ke turant baad frame banao).
 */
#ifndef ZL_FRAME_SCHEDULER_H
#define ZL_FRAME_SCHEDULER_H

#include <stdint.h>

struct zl_frame_sched {
	uint64_t period_ns;        /* refresh period, jaise 13.33 ms (75 Hz) */
	uint64_t margin_ns;        /* vblank se kitna pehle jaagna (0 = band) */
	uint64_t last_flip_ns;     /* pichhla flip (kernel timestamp) */
	uint64_t target_vblank_ns; /* jis vblank ke liye abhi frame ban raha hai */
	unsigned late_wakeups;     /* jaagne ka time pehle hi nikal chuka tha */
	uint64_t max_wake_late_ns; /* jaagne mein sabse zyada der (timer jitter) */
};

void zl_frame_sched_init(struct zl_frame_sched *s, uint64_t period_ns, uint64_t margin_ns);

/* Flip event aane pe bulao. */
void zl_frame_sched_flipped(struct zl_frame_sched *s, uint64_t ts_flip_ns);

/* Agle frame ke liye kab jaagna hai (CLOCK_MONOTONIC ns). target_vblank_ns bhi set karta hai.
 * 0 = turant (pehla frame, margin band, ya waqt pehle hi nikal gaya: late_wakeups++). */
uint64_t zl_frame_sched_wake_time(struct zl_frame_sched *s);

/* Jaagne ke baad bulao: kitni der se jaage (timer jitter) naapta hai. */
void zl_frame_sched_woke(struct zl_frame_sched *s, uint64_t wake_ns);

/* Seedha so jao us waqt tak (event loop ke bina wala tareeka). */
void zl_frame_sched_wait(struct zl_frame_sched *s);

/* CLOCK_MONOTONIC abhi (ns). */
uint64_t zl_now_ns(void);

#endif
