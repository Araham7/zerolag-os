/* zl_trace.h: libzl-trace: userspace events ek timeline pe (kernel ftrace ke saath).
 *
 *   ZL_TRACE_BEGIN("period"); ... ZL_TRACE_END("period");
 *   ZL_TRACE_INSTANT("xrun");
 *   ZL_TRACE_COUNTER("fifo", depth);
 *
 * Tracing sirf tab chalu hai jab process ZL_TRACE_DIR=/dir ke saath shuru ho: tab har thread ka apna
 * DROP_NEWEST zl-ring, aur background thread events /dir/<naam>-<pid>.ztr mein likhta hai. Band ho to har
 * macro sirf ek int check hai. Event = naam ka pointer + type + value (string ki copy nahi: naam literal ho).
 * Timestamp CLOCK_MONOTONIC, wahi jo kernel ftrace "mono" clock deta hai, isliye dono ek timeline pe.
 * "zl-trace export DIR -o trace.json" sab .ztr aur kernel.txt ko Perfetto / chrome://tracing JSON banata hai.
 * Tracing chalu ho to har zl-ring push aur pop bhi apne aap event banta hai (libzl-ring ka hook); export mein
 * push se pop tak teer (flow), aur "zl-trace stats" har ring ka push -> pop latency deta hai. Kisi ring ko
 * chhodna ho to ZL_RING_NO_TRACE.
 */
#ifndef ZL_TRACE_H
#define ZL_TRACE_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

enum zl_trace_type { ZL_TR_BEGIN = 1, ZL_TR_END = 2, ZL_TR_INSTANT = 3, ZL_TR_COUNTER = 4,
                     ZL_TR_RING_PUSH = 5, ZL_TR_RING_POP = 6 };   /* naam = "ring <ring ka naam>", value = sample seq */

extern int zl_trace_on;          /* 1 = ZL_TRACE_DIR set tha */
void zl_trace_event(int type, const char *name, int64_t value);
/* thread ka ring (RT loop se pehle). Tracing band ho to kuch nahi. */
int  zl_trace_thread_init(const char *name, uint32_t slots);
void zl_trace_flush(void);

#define ZL_TRACE_BEGIN(n)      do { if (zl_trace_on) zl_trace_event(ZL_TR_BEGIN, "" n, 0); } while (0)
#define ZL_TRACE_END(n)        do { if (zl_trace_on) zl_trace_event(ZL_TR_END, "" n, 0); } while (0)
#define ZL_TRACE_INSTANT(n)    do { if (zl_trace_on) zl_trace_event(ZL_TR_INSTANT, "" n, 0); } while (0)
#define ZL_TRACE_COUNTER(n, v) do { if (zl_trace_on) zl_trace_event(ZL_TR_COUNTER, "" n, (int64_t)(v)); } while (0)

/* .ztr file format (little-endian):
 *   header: "ZLTR" u32 version(1) u32 pid char comm[16]
 *   'N' u16 id u16 len bytes          naam (pehli baar)
 *   'T' u32 tid u16 len bytes         thread naam
 *   'E' u8 type u16 id u32 tid u64 ts_ns i64 value
 *   'D' u32 tid u64 count             is thread ke itne events chhoote (ring bhara)
 */
#define ZL_TRACE_MAGIC "ZLTR"
#ifdef __cplusplus
}
#endif
#endif
