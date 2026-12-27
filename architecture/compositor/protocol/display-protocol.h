/* display-protocol.h: zl-display protocol v0, app aur zl-compositor ke beech ki baat-cheet.
 *
 * Transport: Unix socket (SOCK_SEQPACKET, har message ek packet), path
 * /run/zl/display.sock (env ZL_DISPLAY_SOCKET se badal sakte ho).
 * Har message: struct zl_dp_hdr + uske type ka body. Pixel memory socket pe nahi
 * jaati: app memfd banata hai, uska fd SCM_RIGHTS se ek baar bhejta hai, aur
 * dono us memory ko mmap kar lete hain (zero copy app se compositor tak).
 * Baad mein (GPU path) yahi jagah dmabuf + fence lenge, aur transport zl-ring pe jayega.
 *
 * Kram:
 *   app  -> HELLO                    comp -> WELCOME (screen size, refresh)
 *   app  -> SURFACE_CREATE           comp -> SURFACE_CREATED (id)
 *   app  -> BUFFER_ATTACH + fd (x2)  (do buffer: ek pe app likhe, doosra compositor padhe)
 *   app  -> COMMIT (buffer, damage)  comp -> RELEASE (buffer phir likh sakte ho)
 *                                    comp -> FRAME_DONE (ts_flip: kab screen pe aaya)
 *   comp -> INPUT (surface ke andar ke coordinates, kernel timestamp)
 */
#ifndef ZL_DISPLAY_PROTOCOL_H
#define ZL_DISPLAY_PROTOCOL_H

#include <stdint.h>

#define ZL_DP_VERSION        1
#define ZL_DP_SOCKET_DEFAULT "/run/zl/display.sock"
#define ZL_DP_FORMAT_XRGB8888 0x34325258u   /* DRM fourcc 'XR24' */
#define ZL_DP_MAX_BUFFERS    2              /* har surface pe */
#define ZL_DP_MAX_MSG        64             /* sabse bada message (bytes) */

enum zl_dp_type {
	ZL_DP_HELLO = 1,
	ZL_DP_WELCOME,
	ZL_DP_SURFACE_CREATE,
	ZL_DP_SURFACE_CREATED,
	ZL_DP_BUFFER_ATTACH,
	ZL_DP_COMMIT,
	ZL_DP_RELEASE,
	ZL_DP_FRAME_DONE,
	ZL_DP_INPUT,
	ZL_DP_ERROR,
};

struct zl_dp_hdr { uint32_t type, size; };   /* size = poora message, hdr ke saath */

struct zl_dp_hello   { struct zl_dp_hdr h; uint32_t version; };
struct zl_dp_welcome { struct zl_dp_hdr h; uint32_t version, screen_w, screen_h; uint64_t period_ns; };

struct zl_dp_surface_create  { struct zl_dp_hdr h; int32_t x, y; uint32_t w, h_px; };
struct zl_dp_surface_created { struct zl_dp_hdr h; uint32_t surface; };

/* fd is message ke saath SCM_RIGHTS mein. Memory size >= stride * height. */
struct zl_dp_buffer_attach {
	struct zl_dp_hdr h;
	uint32_t surface, buffer;      /* buffer = 0 ya 1 */
	uint32_t stride, format;
};

/* Buffer ke andar ka badla hissa (damage) surface coordinates mein.
 * input_ts_ns: is frame ne jis input ka jawab diya uska kernel time (0 = koi nahi),
 * taaki compositor poora "touch -> app -> screen" time naap sake. */
struct zl_dp_commit {
	struct zl_dp_hdr h;
	uint32_t surface, buffer;
	int32_t dx, dy; uint32_t dw, dh;
	uint64_t input_ts_ns;
};

struct zl_dp_release    { struct zl_dp_hdr h; uint32_t surface, buffer; };
struct zl_dp_frame_done { struct zl_dp_hdr h; uint32_t surface, seq; uint64_t ts_flip_ns; };

struct zl_dp_input {
	struct zl_dp_hdr h;
	uint32_t surface;
	int32_t x, y;                  /* surface ke andar */
	uint32_t down;                 /* ungli screen pe / button daba */
	uint64_t ts_ns;                /* kernel evdev timestamp, CLOCK_MONOTONIC */
};

struct zl_dp_error { struct zl_dp_hdr h; uint32_t code; };   /* code = galat message ka type */

#endif
