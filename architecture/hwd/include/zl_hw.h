/* zl_hw.h: Hardware Tree (/hw) ke shared definitions: sample formats, schema, node table.
 * zl-hwd (daemon), backends aur zl-hw CLI teeno isi ko use karte hain.
 * Design: docs/architecture.md "Layer 4: Hardware Tree (/hw) aur zl-hwd".
 */
#ifndef ZL_HW_H
#define ZL_HW_H

#include <stdint.h>
#include <stddef.h>

#define ZL_HW_SOCK        "/run/zl/hw.sock"
#define ZL_HW_NODES_FILE  "/run/zl/hw-nodes"
#define ZL_HW_SET_SOCK    "/run/zl/hw-set.sock"   /* output nodes: "SET node=/hw/x value=1" */
#define ZL_HW_MAX_NODES   32
#define ZL_HW_MAX_RATES   8          /* ek node pe kitne alag rate (decimation) ke ring */

/* sample formats (zl_ring_hdr.sample_format). Matlab kabhi nahi badalta: naya format = naya id. */
enum zl_hw_format {
	ZL_FMT_NONE = 0,
	ZL_FMT_VEC3_F32 = 1,             /* gyro, accel, magnetometer */
	ZL_FMT_F32 = 2,                  /* light, pressure, proximity (mm) */
	ZL_FMT_PCM_S16_48K_1MS = 3,      /* mic/speaker: 48 kHz mono, har sample = 1 ms ka block (48 frames) */
	ZL_FMT_GPS = 4,
	ZL_FMT_ORIENT = 5,               /* zl-sensord: quaternion + roll/pitch/yaw (rad) */
	ZL_FMT_PCM_S16_48K_1MS_STEREO = 6, /* 48 kHz stereo, 1 ms block, interleaved L R (48 frames = 96 samples) */
	ZL_FMT_GPIO = 7,                 /* GPIO line: har badlaav ek sample (ts = kernel ka IRQ pal) */
};

struct zl_hw_vec3 { float x, y, z; };
struct zl_hw_f32 { float v; };
#define ZL_HW_PCM_FRAMES 48
struct zl_hw_pcm { int16_t s[ZL_HW_PCM_FRAMES]; };
struct zl_hw_pcm2 { int16_t s[2 * ZL_HW_PCM_FRAMES]; };   /* L0 R0 L1 R1 ... */
/* edge: 0 = halat (shuru ki value, ya output pe SET), 1 = rising (0 -> 1), 2 = falling (1 -> 0).
 * value logical hai (active_low ke baad). line_seqno: kernel ka event number. dropped: ab tak kitne
 * events kernel ki queue mein chhoote (seqno ke gap se). */
#define ZL_GPIO_STATE   0
#define ZL_GPIO_RISING  1
#define ZL_GPIO_FALLING 2
struct zl_hw_gpio { uint32_t value, edge, line_seqno, dropped; };
struct zl_hw_gps { double lat, lon, alt; uint32_t fix, sats; };
struct zl_hw_orient { float qw, qx, qy, qz; float roll, pitch, yaw; uint32_t flags; };   /* flags: ZL_ORIENT_* */
#define ZL_ORIENT_SETTLING 1u     /* filter abhi shuru hua / reset hua */

/* format ka naam (hwmap.toml mein), size, schema string (unit ke bina) */
int         zl_hw_format_parse(const char *name);
const char *zl_hw_format_name(int fmt);
size_t      zl_hw_format_size(int fmt);
const char *zl_hw_format_schema(int fmt);
/* schema_hash = SHA-256("<schema>unit=<unit>") ke pehle 8 bytes (little-endian u64) */
uint64_t    zl_hw_schema_hash(int fmt, const char *unit);
void        zl_hw_sha256(const void *data, size_t len, uint8_t out[32]);
/* ek sample ko insaan ke padhne layak line mein */
int         zl_hw_format_print(int fmt, const void *payload, size_t len, char *out, size_t cap);

/* hwmap.toml ka ek node */
struct zl_hw_node_cfg {
	char     path[64];           /* "/hw/gyro" */
	char     subsystem[16];      /* "sim" | "gpiod" (aage iio, alsa ...) */
	char     signal[16];         /* sim: sine3 | const | tone | gps | motion_gyro | motion_accel | replay */
	char     unit[16];
	int      format;             /* ZL_FMT_* */
	uint32_t rate_hz_max;        /* PCM ke liye: blocks per second (1000 = 1 ms blocks) */
	uint32_t slots;              /* ring ke slots, 2 ki power (0 = khud) */
	double   value;              /* const signal ki value */
	int      sensitive;          /* 1 = zl-capd token chahiye */
	int      cpu;                /* producer thread ka CPU (-1 = koi bhi) */
	int      fifo;               /* SCHED_FIFO priority (0 = normal) */
	char     file[128];          /* signal = "replay": recording (CSV, ya PCM ke liye raw s16le) */
	int      loop;               /* replay: khatam pe shuru se (default 1), 0 = aakhri sample pe ruko */
	/* subsystem = "gpiod": asli GPIO line, kernel ka GPIO character device (uAPI v2) */
	char     chip[48];           /* "/dev/gpiochip0" ya chip ka label ("zl-sim") */
	uint32_t line;               /* chip pe line number */
	int      output;             /* direction = "output": zl-hw set / ZL_HW_SET_SOCK se likho */
	int      edge;               /* input: 1 rising, 2 falling, 3 dono (default) */
	int      bias;               /* 0 jaisa hai, 1 pull-up, 2 pull-down, 3 disable */
	int      active_low;
	uint32_t debounce_us;
	char     set_uids[64];       /* output: kaun likh sakta hai, "1000,1001" (root hamesha) */
};

/* hwmap.toml padho. *n = nodes. Galat node chhoda jaata hai (log ke saath). 0 ya -errno. */
int zl_hwmap_load(const char *path, struct zl_hw_node_cfg *nodes, int max, int *n);
/* string se (tests ke liye). errs = kitne nodes/lines galat */
int zl_hwmap_parse(const char *text, struct zl_hw_node_cfg *nodes, int max, int *n, int *errs);

int zl_hwd_main(int argc, char **argv);

/* gpiod backend (src/gpiod.c). open: line maango (input + edges, ya output + shuru ki value).
 * 0 ya -errno, why mein wajah. read: events (value logical), n ya -errno. */
struct zl_gpio_ev { uint64_t ts_ns; uint32_t value, edge, line_seqno; };
int zl_gpiod_open(const struct zl_hw_node_cfg *c, int init_value, int *line_fd, char *why, size_t cap);
int zl_gpiod_get(int fd, int *value);
int zl_gpiod_set(int fd, int value);
int zl_gpiod_read(int fd, struct zl_gpio_ev *ev, int max);
/* zl-hw set ke liye: output node pe value likho. 0 ya -errno, why mein zl-hwd ka jawab */
int zl_hw_set(const char *sock, const char *node, int value, char *why, size_t cap);

#endif
