/* zl_log.h: libzl-log: RT thread se log, bina ruke.
 *
 *   ZL_LOG(ZL_W, "xrun %llu, fifo %u", xruns, depth);
 *
 * Call pe sirf ek binary record (format string ka pointer + args ke typed values, strings ki copy) us thread
 * ke apne zl-ring mein jaata hai: na malloc, na lock, na syscall, na snprintf. Text banana aur bhejna process
 * ka background "flusher" thread karta hai (har 5 ms). Ring bhara ho (DROP_NEWEST) to naya log chhoot jaata hai
 * aur ginti hoti hai; RT thread kabhi nahi rukta. Agla line batata hai "(N log chhoote)".
 *
 * Har thread pehle zl_log_thread_init() bulaye (RT kaam shuru hone se pehle: ring banana memfd/mmap hai).
 * Na bulaya to pehla ZL_LOG khud bulata hai (tab woh ek call RT-safe nahi).
 *
 * Kahan jaata hai (env ZL_LOG_SINK): "logd" (default: /run/zl/log.sock pe zl-logd; na mile to stderr,
 * har 1 s dobara koshish), "logd:/path.sock", "stderr", "file:/path". ZL_LOG_LEVEL=E|W|I|D (default I).
 * Format: %d %i %u %x %X %o %c %s %p %f %F %e %E %g %G %%, flags/width/precision, length modifiers chalte hain
 * (andar sab 64-bit). Zyada se zyada 8 args, strings milake ~150 bytes (lambi string ".." se kati).
 */
#ifndef ZL_LOG_H
#define ZL_LOG_H
#include <stdint.h>
#include <stddef.h>
#ifdef __cplusplus
extern "C" {
#endif

enum zl_log_level { ZL_E = 0, ZL_W = 1, ZL_I = 2, ZL_D = 3 };
#define ZL_LOG_SOCK "/run/zl/log.sock"
#define ZL_LOG_FILE "/run/zl/log/zl.log"

enum { ZL_LA_I = 1, ZL_LA_U, ZL_LA_F, ZL_LA_S, ZL_LA_P };
struct zl_log_arg { uint8_t t; union { int64_t i; uint64_t u; double f; const char *s; const void *p; } v; };

static inline struct zl_log_arg zl__ai(long long x) { struct zl_log_arg a; a.t = ZL_LA_I; a.v.i = x; return a; }
static inline struct zl_log_arg zl__au(unsigned long long x) { struct zl_log_arg a; a.t = ZL_LA_U; a.v.u = x; return a; }
static inline struct zl_log_arg zl__af(double x) { struct zl_log_arg a; a.t = ZL_LA_F; a.v.f = x; return a; }
static inline struct zl_log_arg zl__as(const char *x) { struct zl_log_arg a; a.t = ZL_LA_S; a.v.s = x; return a; }
static inline struct zl_log_arg zl__ap(const void *x) { struct zl_log_arg a; a.t = ZL_LA_P; a.v.p = x; return a; }

#define ZL__A(x) _Generic((x), \
	_Bool: zl__au, char: zl__ai, signed char: zl__ai, short: zl__ai, int: zl__ai, long: zl__ai, long long: zl__ai, \
	unsigned char: zl__au, unsigned short: zl__au, unsigned int: zl__au, unsigned long: zl__au, unsigned long long: zl__au, \
	float: zl__af, double: zl__af, char *: zl__as, const char *: zl__as, default: zl__ap)(x)

#define ZL__N(...) ZL__N_(__VA_ARGS__ __VA_OPT__(,) 8, 7, 6, 5, 4, 3, 2, 1, 0)
#define ZL__N_(a, b, c, d, e, f, g, h, n, ...) n
#define ZL__M0()
#define ZL__M1(a) ZL__A(a)
#define ZL__M2(a, ...) ZL__A(a), ZL__M1(__VA_ARGS__)
#define ZL__M3(a, ...) ZL__A(a), ZL__M2(__VA_ARGS__)
#define ZL__M4(a, ...) ZL__A(a), ZL__M3(__VA_ARGS__)
#define ZL__M5(a, ...) ZL__A(a), ZL__M4(__VA_ARGS__)
#define ZL__M6(a, ...) ZL__A(a), ZL__M5(__VA_ARGS__)
#define ZL__M7(a, ...) ZL__A(a), ZL__M6(__VA_ARGS__)
#define ZL__M8(a, ...) ZL__A(a), ZL__M7(__VA_ARGS__)
#define ZL__CAT(a, b) ZL__CAT_(a, b)
#define ZL__CAT_(a, b) a##b

extern int zl_log_level;
/* level chhota/barabar zl_log_level ho tabhi record banta hai (D sabse zyada) */
#define ZL_LOG(lvl, fmt, ...) do { if ((int)(lvl) <= zl_log_level) { \
	const struct zl_log_arg zl__args[] = { zl__ai(0) __VA_OPT__(, ZL__CAT(ZL__M, ZL__N(__VA_ARGS__))(__VA_ARGS__)) }; \
	zl_log_write((lvl), "" fmt, ZL__N(__VA_ARGS__), zl__args + 1); } } while (0)

/* thread ka ring banao (RT kaam se pehle). name = thread ka naam log mein (NULL = comm). 0 ya -errno */
int  zl_log_thread_init(const char *name, uint32_t slots);
/* record likho: fmt string literal hona chahiye (pointer flusher tak zinda rehna chahiye). RT-safe. */
void zl_log_write(int lvl, const char *fmt, int n, const struct zl_log_arg *args);
/* sab rings abhi khaali karo aur bhejo (blocking, RT thread se mat bulao). Exit pe atexit se bhi. */
void zl_log_flush(void);
struct zl_log_stats { uint64_t written, dropped, lines, sink_errors; };
void zl_log_get_stats(struct zl_log_stats *st);

/* flusher ka kaam (tests/CLI): ek record ko text mein */
int  zl_log_format(const char *fmt, int n, const struct zl_log_arg *args, const char *strbuf, char *out, size_t cap);

int  zl_logd_main(int argc, char **argv);
#ifdef __cplusplus
}
#endif
#endif
