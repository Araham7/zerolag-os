/* kms.h: zl-compositor ka DRM/KMS hissa (bina libdrm, seedhe kernel ioctl).
 *
 * Kaam: /dev/dri/cardN kholna, connector + CRTC + primary plane dhoondhna,
 * do "dumb" buffer (CPU se likhne wale) banana, aur atomic commit se unhe
 * baari baari screen pe bhejna. Har flip ka kernel timestamp wapas milta hai.
 */
#ifndef ZL_KMS_H
#define ZL_KMS_H

#include <stdint.h>

#define ZL_NBUF 2

struct zl_buf {
	uint32_t handle, fb_id, pitch;
	uint64_t size;
	uint32_t *px;           /* mmap kiya hua pixel memory (XRGB8888) */
};

struct zl_kms {
	int fd;
	uint32_t conn_id, crtc_id, plane_id, mode_blob;
	uint32_t w, h, refresh_mhz;   /* refresh mHz mein, jaise 60000 */
	struct zl_buf buf[ZL_NBUF];
	/* property ids (atomic commit ke liye) */
	uint32_t p_conn_crtc, p_crtc_active, p_crtc_mode;
	uint32_t p_fb, p_crtc, p_sx, p_sy, p_sw, p_sh, p_cx, p_cy, p_cw, p_ch;
};

/* path NULL ho to /dev/dri/card0. 0 = theek, -1 = galti (stderr pe wajah). */
int zl_kms_open(struct zl_kms *k, const char *path);

/* Pehla commit: mode set + buffer idx screen pe. Blocking. */
int zl_kms_modeset(struct zl_kms *k, int idx);

/* Agla frame: buffer idx ko agle vblank pe dikhao. Non-blocking,
 * flip hone pe fd pe event aata hai. */
int zl_kms_flip(struct zl_kms *k, int idx);

/* Flip event ka intezaar. *ts_ns = kernel ka flip timestamp (CLOCK_MONOTONIC),
 * *seq = vblank number. 0 = theek. */
int zl_kms_wait_flip(struct zl_kms *k, uint64_t *ts_ns, uint32_t *seq);

void zl_kms_close(struct zl_kms *k);

#endif
