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
};

struct zl_hw_vec3 { float x, y, z; };
struct zl_hw_f32 { float v; };
#define ZL_HW_PCM_FRAMES 48
struct zl_hw_pcm { int16_t s[ZL_HW_PCM_FRAMES]; };
struct zl_hw_pcm2 { int16_t s[2 * ZL_HW_PCM_FRAMES]; };   /* L0 R0 L1 R1 ... */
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
	char     subsystem[16];      /* "sim" (aage iio, gpiod, alsa ...) */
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
};

/* hwmap.toml padho. *n = nodes. Galat node chhoda jaata hai (log ke saath). 0 ya -errno. */
int zl_hwmap_load(const char *path, struct zl_hw_node_cfg *nodes, int max, int *n);
/* string se (tests ke liye). errs = kitne nodes/lines galat */
int zl_hwmap_parse(const char *text, struct zl_hw_node_cfg *nodes, int max, int *n, int *errs);

int zl_hwd_main(int argc, char **argv);

#endif
