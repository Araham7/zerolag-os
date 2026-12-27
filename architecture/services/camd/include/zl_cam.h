/* zl-camd: camera ka V4L2 capture, bina copy (dmabuf) kai apps tak.
 *
 * Raasta: sensor -> kernel driver (phone pe CAMSS, test pe vivid) -> V4L2 buffers
 * (MMAP, EXPBUF se dmabuf) -> zl-camd har app ko shuru mein saare dmabuf fds de deta
 * hai (sirf padhne ke liye). Har frame pe sirf ek chhota sandesh jaata hai: kaunsa
 * buffer, seq, kernel ka timestamp. App padh ke "REL" bhejta hai; jab sab apps chhod
 * dein tab buffer driver ko wapas.
 *
 * Niyam:
 *  - koi app na ho to streaming band (camera band = privacy + bijli). Halat file mein
 *    "state on" UI ke privacy nishaan ke liye.
 *  - dheema app camera ko nahi rokta: ek app max ZL_CAM_MAX_HELD frames pakad sakta hai,
 *    us se zyada hon to naye frames use skip (gina jaata hai), baaki apps ko milte rahte.
 *  - app gaya (crash bhi) to uske pakde buffers wapas.
 *  - ijazat: root aur --allow-uids wale system uids seedha; baaki apps ko zl-capd ka
 *    token chahiye (node /hw/camera/back, verbs read+stream). User ijazat wapas le
 *    (zl-capd revoke) to us app ko turant BYE (EKEYREVOKED) aur uske buffers wapas.
 */
#ifndef ZL_CAM_H
#define ZL_CAM_H
#include <stdint.h>
#include <stddef.h>
#include <sys/types.h>

#define ZL_CAM_SOCK      "/run/zl/cam.sock"
#define ZL_CAM_NODE      "/hw/camera/back"
#define ZL_CAM_STATUS    "/run/zl/camera"
#define ZL_CAM_MAX_BUFS  8
#define ZL_CAM_MAX_HELD  2

enum { ZL_CAM_MSG_HELLO = 1, ZL_CAM_MSG_FRAME = 2, ZL_CAM_MSG_REL = 3, ZL_CAM_MSG_BYE = 4, ZL_CAM_MSG_OPEN = 5 };

struct zl_cam_open_msg {         /* app -> server, pehla sandesh; saath mein token fd (ho to) */
	uint32_t type, flags;
};
struct zl_cam_bye_msg {          /* server -> app: mana (EACCES/EBUSY) ya ijazat gayi (EKEYREVOKED) */
	uint32_t type, err;
	char     why[96];
};

struct zl_cam_hello {            /* server -> app, saath mein nbuf dmabuf fds */
	uint32_t type, nbuf;
	uint32_t width, height, fourcc, stride, size;
	uint32_t fps_num, fps_den;
	char     card[32];
};
struct zl_cam_frame_msg {        /* server -> app */
	uint32_t type, index;
	uint32_t bytes, flags;
	uint64_t seq, ts_ns;         /* ts: CLOCK_MONOTONIC, driver ka (phone pe frame poora hone ka waqt) */
	uint64_t dq_ns;              /* zl-camd ne driver se kab liya (CLOCK_MONOTONIC) */
};
struct zl_cam_rel_msg {          /* app -> server */
	uint32_t type, index;
	uint64_t seq;
};

/* ---- app ki library ---- */
struct zl_cam;
struct zl_cam_frame {
	const uint8_t *data;         /* sirf padhne ke liye mapping */
	uint32_t index, bytes;
	uint64_t seq, ts_ns, dq_ns;
};
int  zl_cam_open(const char *sock, struct zl_cam **out);            /* 0 / -errno (-EACCES ijazat nahi) */
/* token_fd: zl_cap_request(.., ZL_CAM_NODE, ZL_CAP_READ|ZL_CAP_STREAM, ..) ka; -1 = bina token */
int  zl_cam_open_token(const char *sock, int token_fd, struct zl_cam **out, char *why, size_t why_cap);
const struct zl_cam_hello *zl_cam_info(const struct zl_cam *c);
int  zl_cam_fd(const struct zl_cam *c);                             /* poll ke liye */
int  zl_cam_next(struct zl_cam *c, struct zl_cam_frame *f, int timeout_ms); /* 1 frame, 0 timeout, -errno (-EKEYREVOKED ijazat gayi) */
int  zl_cam_release(struct zl_cam *c, const struct zl_cam_frame *f);
int  zl_cam_buf_fd(const struct zl_cam *c, uint32_t index);         /* dmabuf (GPU/encoder ko seedha) */
void zl_cam_close(struct zl_cam *c);

/* ---- daemon ---- */
int zl_camd_main(int argc, char **argv);

#endif
