/* kms.c: DRM/KMS atomic modesetting, sirf kernel ke uapi headers se (koi libdrm nahi).
 * Har ioctl ka matlab uske paas likha hai. Galti pe stderr pe saaf wajah, crash nahi.
 */
#define _GNU_SOURCE
#include "kms.h"

#include <drm/drm.h>
#include <drm/drm_fourcc.h>
#include <drm/drm_mode.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>

#define U64(p) ((uint64_t)(uintptr_t)(p))
#define ZL_PLANE_PRIMARY 1   /* plane "type" property: 0 overlay, 1 primary, 2 cursor */

static int xioctl(int fd, unsigned long req, void *arg)
{
	int r;
	do r = ioctl(fd, req, arg); while (r == -1 && (errno == EINTR || errno == EAGAIN));
	return r;
}

#define FAIL(...) do { fprintf(stderr, "zl-kms: " __VA_ARGS__); fputc('\n', stderr); return -1; } while (0)

/* Object (connector/crtc/plane) ki property ka id naam se dhoondho. val != NULL ho to value bhi. */
static uint32_t find_prop(int fd, uint32_t obj, uint32_t type, const char *name, uint64_t *val)
{
	struct drm_mode_obj_get_properties op = { .obj_id = obj, .obj_type = type };
	if (xioctl(fd, DRM_IOCTL_MODE_OBJ_GETPROPERTIES, &op)) return 0;
	uint32_t *ids = calloc(op.count_props, sizeof *ids);
	uint64_t *vals = calloc(op.count_props, sizeof *vals);
	uint32_t found = 0;
	if (!ids || !vals) goto out;
	op.props_ptr = U64(ids); op.prop_values_ptr = U64(vals);
	if (xioctl(fd, DRM_IOCTL_MODE_OBJ_GETPROPERTIES, &op)) goto out;
	for (uint32_t i = 0; i < op.count_props && !found; i++) {
		struct drm_mode_get_property p = { .prop_id = ids[i] };
		if (xioctl(fd, DRM_IOCTL_MODE_GETPROPERTY, &p)) continue;
		if (!strcmp(p.name, name)) { found = ids[i]; if (val) *val = vals[i]; }
	}
out:
	free(ids); free(vals);
	return found;
}

static int make_buf(struct zl_kms *k, struct zl_buf *b)
{
	struct drm_mode_create_dumb cd = { .width = k->w, .height = k->h, .bpp = 32 };
	if (xioctl(k->fd, DRM_IOCTL_MODE_CREATE_DUMB, &cd)) FAIL("CREATE_DUMB: %s", strerror(errno));
	b->handle = cd.handle; b->pitch = cd.pitch; b->size = cd.size;

	struct drm_mode_fb_cmd2 fb = { .width = k->w, .height = k->h,
		.pixel_format = DRM_FORMAT_XRGB8888 };
	fb.handles[0] = b->handle; fb.pitches[0] = b->pitch;
	if (xioctl(k->fd, DRM_IOCTL_MODE_ADDFB2, &fb)) FAIL("ADDFB2: %s", strerror(errno));
	b->fb_id = fb.fb_id;

	struct drm_mode_map_dumb md = { .handle = b->handle };
	if (xioctl(k->fd, DRM_IOCTL_MODE_MAP_DUMB, &md)) FAIL("MAP_DUMB: %s", strerror(errno));
	b->px = mmap(NULL, b->size, PROT_READ | PROT_WRITE, MAP_SHARED, k->fd, md.offset);
	if (b->px == MAP_FAILED) FAIL("mmap: %s", strerror(errno));
	memset(b->px, 0, b->size);
	return 0;
}

int zl_kms_open(struct zl_kms *k, const char *path)
{
	memset(k, 0, sizeof *k);
	k->fd = open(path ? path : "/dev/dri/card0", O_RDWR | O_CLOEXEC);
	if (k->fd < 0) FAIL("%s khul nahi raha: %s", path ? path : "/dev/dri/card0", strerror(errno));

	/* Atomic API aur saare planes (primary/cursor/overlay) dekhne ke liye. */
	struct drm_set_client_cap cap = { DRM_CLIENT_CAP_UNIVERSAL_PLANES, 1 };
	if (xioctl(k->fd, DRM_IOCTL_SET_CLIENT_CAP, &cap)) FAIL("UNIVERSAL_PLANES: %s", strerror(errno));
	cap.capability = DRM_CLIENT_CAP_ATOMIC;
	if (xioctl(k->fd, DRM_IOCTL_SET_CLIENT_CAP, &cap)) FAIL("ATOMIC nahi: %s", strerror(errno));

	/* 1) Resources: kitne CRTC aur connector hain. Do baar: pehle ginti, phir list. */
	struct drm_mode_card_res res = {0};
	if (xioctl(k->fd, DRM_IOCTL_MODE_GETRESOURCES, &res)) FAIL("GETRESOURCES: %s", strerror(errno));
	uint32_t crtcs[32] = {0}, conns[32] = {0}, encs[32] = {0};
	if (res.count_crtcs > 32 || res.count_connectors > 32 || res.count_encoders > 32) FAIL("bahut zyada objects");
	res.count_fbs = 0;
	res.crtc_id_ptr = U64(crtcs); res.connector_id_ptr = U64(conns); res.encoder_id_ptr = U64(encs);
	if (xioctl(k->fd, DRM_IOCTL_MODE_GETRESOURCES, &res)) FAIL("GETRESOURCES 2: %s", strerror(errno));

	/* 2) Pehla jude hue (connected) connector aur uska pehla (preferred) mode. */
	struct drm_mode_modeinfo mode = {0};
	uint32_t enc_id = 0;
	for (uint32_t i = 0; i < res.count_connectors && !k->conn_id; i++) {
		struct drm_mode_get_connector c = { .connector_id = conns[i] };
		if (xioctl(k->fd, DRM_IOCTL_MODE_GETCONNECTOR, &c)) continue;
		if (c.connection != 1 || !c.count_modes) continue;   /* 1 = connected */
		struct drm_mode_modeinfo *modes = calloc(c.count_modes, sizeof *modes);
		uint32_t *ce = calloc(c.count_encoders ? c.count_encoders : 1, sizeof *ce);
		if (!modes || !ce) { free(modes); free(ce); FAIL("memory"); }
		c.modes_ptr = U64(modes); c.encoders_ptr = U64(ce);
		c.count_props = 0;
		if (!xioctl(k->fd, DRM_IOCTL_MODE_GETCONNECTOR, &c) && c.count_modes) {
			uint32_t pick = 0;
			for (uint32_t m = 0; m < c.count_modes; m++)
				if (modes[m].type & DRM_MODE_TYPE_PREFERRED) { pick = m; break; }
			mode = modes[pick];
			k->conn_id = conns[i];
			enc_id = c.encoder_id ? c.encoder_id : (c.count_encoders ? ce[0] : 0);
		}
		free(modes); free(ce);
	}
	if (!k->conn_id) FAIL("koi connected display nahi mila");
	k->w = mode.hdisplay; k->h = mode.vdisplay;
	if (mode.htotal && mode.vtotal)
		k->refresh_mhz = (uint32_t)((uint64_t)mode.clock * 1000000ull / ((uint64_t)mode.htotal * mode.vtotal));

	/* 3) Encoder se CRTC: jo CRTC is encoder ke saath chal sakta hai. */
	struct drm_mode_get_encoder e = { .encoder_id = enc_id };
	if (!enc_id || xioctl(k->fd, DRM_IOCTL_MODE_GETENCODER, &e)) FAIL("encoder nahi mila");
	int crtc_idx = -1;
	for (uint32_t i = 0; i < res.count_crtcs; i++)
		if (e.possible_crtcs & (1u << i)) { crtc_idx = (int)i; break; }
	if (crtc_idx < 0) FAIL("koi CRTC nahi");
	k->crtc_id = crtcs[crtc_idx];

	/* 4) Primary plane: jo is CRTC pe chal sake aur jiska "type" = PRIMARY (1). */
	struct drm_mode_get_plane_res pr = {0};
	uint32_t planes[64] = {0};
	if (xioctl(k->fd, DRM_IOCTL_MODE_GETPLANERESOURCES, &pr) || pr.count_planes > 64) FAIL("planes");
	pr.plane_id_ptr = U64(planes);
	if (xioctl(k->fd, DRM_IOCTL_MODE_GETPLANERESOURCES, &pr)) FAIL("planes 2");
	for (uint32_t i = 0; i < pr.count_planes && !k->plane_id; i++) {
		struct drm_mode_get_plane gp = { .plane_id = planes[i] };
		if (xioctl(k->fd, DRM_IOCTL_MODE_GETPLANE, &gp)) continue;
		if (!(gp.possible_crtcs & (1u << crtc_idx))) continue;
		uint64_t t = 99;
		if (find_prop(k->fd, planes[i], DRM_MODE_OBJECT_PLANE, "type", &t) && t == ZL_PLANE_PRIMARY)
			k->plane_id = planes[i];
	}
	if (!k->plane_id) FAIL("primary plane nahi mila");

	/* 5) Atomic commit ke liye property ids. */
	k->p_conn_crtc   = find_prop(k->fd, k->conn_id, DRM_MODE_OBJECT_CONNECTOR, "CRTC_ID", NULL);
	k->p_crtc_active = find_prop(k->fd, k->crtc_id, DRM_MODE_OBJECT_CRTC, "ACTIVE", NULL);
	k->p_crtc_mode   = find_prop(k->fd, k->crtc_id, DRM_MODE_OBJECT_CRTC, "MODE_ID", NULL);
	const char *pn[] = { "FB_ID", "CRTC_ID", "SRC_X", "SRC_Y", "SRC_W", "SRC_H",
	                     "CRTC_X", "CRTC_Y", "CRTC_W", "CRTC_H" };
	uint32_t *pp[] = { &k->p_fb, &k->p_crtc, &k->p_sx, &k->p_sy, &k->p_sw, &k->p_sh,
	                   &k->p_cx, &k->p_cy, &k->p_cw, &k->p_ch };
	for (int i = 0; i < 10; i++)
		if (!(*pp[i] = find_prop(k->fd, k->plane_id, DRM_MODE_OBJECT_PLANE, pn[i], NULL)))
			FAIL("plane property %s nahi", pn[i]);
	if (!k->p_conn_crtc || !k->p_crtc_active || !k->p_crtc_mode) FAIL("CRTC/connector property nahi");

	/* 6) Mode ko blob bana ke kernel ko do (MODE_ID property isi blob ka id leti hai). */
	struct drm_mode_create_blob blob = { .data = U64(&mode), .length = sizeof mode };
	if (xioctl(k->fd, DRM_IOCTL_MODE_CREATEPROPBLOB, &blob)) FAIL("mode blob: %s", strerror(errno));
	k->mode_blob = blob.blob_id;

	for (int i = 0; i < ZL_NBUF; i++)
		if (make_buf(k, &k->buf[i])) return -1;
	return 0;
}

/* Ek atomic request: (object, property, value) ki list. */
struct areq { uint32_t obj[4], cnt[4], prop[24]; uint64_t val[24]; int nobj, n; };

static void add(struct areq *r, uint32_t obj, uint32_t prop, uint64_t val)
{
	if (!r->nobj || r->obj[r->nobj - 1] != obj) { r->obj[r->nobj] = obj; r->cnt[r->nobj++] = 0; }
	r->cnt[r->nobj - 1]++;
	r->prop[r->n] = prop; r->val[r->n++] = val;
}

static void add_plane(struct areq *r, struct zl_kms *k, int idx)
{
	add(r, k->plane_id, k->p_fb, k->buf[idx].fb_id);
	add(r, k->plane_id, k->p_crtc, k->crtc_id);
	add(r, k->plane_id, k->p_sx, 0);
	add(r, k->plane_id, k->p_sy, 0);
	add(r, k->plane_id, k->p_sw, (uint64_t)k->w << 16);   /* SRC_* 16.16 fixed point */
	add(r, k->plane_id, k->p_sh, (uint64_t)k->h << 16);
	add(r, k->plane_id, k->p_cx, 0);
	add(r, k->plane_id, k->p_cy, 0);
	add(r, k->plane_id, k->p_cw, k->w);
	add(r, k->plane_id, k->p_ch, k->h);
}

static int commit(struct zl_kms *k, struct areq *r, uint32_t flags)
{
	struct drm_mode_atomic a = { .flags = flags, .count_objs = (uint32_t)r->nobj,
		.objs_ptr = U64(r->obj), .count_props_ptr = U64(r->cnt),
		.props_ptr = U64(r->prop), .prop_values_ptr = U64(r->val) };
	if (xioctl(k->fd, DRM_IOCTL_MODE_ATOMIC, &a)) FAIL("atomic commit: %s", strerror(errno));
	return 0;
}

int zl_kms_modeset(struct zl_kms *k, int idx)
{
	struct areq r = {0};
	add(&r, k->conn_id, k->p_conn_crtc, k->crtc_id);
	add(&r, k->crtc_id, k->p_crtc_active, 1);
	add(&r, k->crtc_id, k->p_crtc_mode, k->mode_blob);
	add_plane(&r, k, idx);
	return commit(k, &r, DRM_MODE_ATOMIC_ALLOW_MODESET);
}

int zl_kms_flip(struct zl_kms *k, int idx)
{
	struct areq r = {0};
	add(&r, k->plane_id, k->p_fb, k->buf[idx].fb_id);
	return commit(k, &r, DRM_MODE_ATOMIC_NONBLOCK | DRM_MODE_PAGE_FLIP_EVENT);
}

int zl_kms_wait_flip(struct zl_kms *k, uint64_t *ts_ns, uint32_t *seq)
{
	struct pollfd p = { .fd = k->fd, .events = POLLIN };
	for (;;) {
		int r = poll(&p, 1, 1000);
		if (r < 0 && errno == EINTR) continue;
		if (r <= 0) FAIL("1 second tak flip event nahi aaya");
		char buf[1024];
		ssize_t n = read(k->fd, buf, sizeof buf);
		if (n < 0) { if (errno == EINTR || errno == EAGAIN) continue; FAIL("event read: %s", strerror(errno)); }
		for (ssize_t off = 0; off + (ssize_t)sizeof(struct drm_event) <= n; ) {
			struct drm_event *ev = (struct drm_event *)(buf + off);
			if (ev->length < sizeof *ev) break;
			if (ev->type == DRM_EVENT_FLIP_COMPLETE) {
				struct drm_event_vblank *vb = (struct drm_event_vblank *)ev;
				*ts_ns = (uint64_t)vb->tv_sec * 1000000000ull + (uint64_t)vb->tv_usec * 1000ull;
				*seq = vb->sequence;
				return 0;
			}
			off += ev->length;
		}
	}
}

void zl_kms_close(struct zl_kms *k)
{
	for (int i = 0; i < ZL_NBUF; i++) {
		struct zl_buf *b = &k->buf[i];
		if (b->px && b->px != MAP_FAILED) munmap(b->px, b->size);
		if (b->fb_id) xioctl(k->fd, DRM_IOCTL_MODE_RMFB, &b->fb_id);
		if (b->handle) { struct drm_mode_destroy_dumb d = { b->handle }; xioctl(k->fd, DRM_IOCTL_MODE_DESTROY_DUMB, &d); }
	}
	if (k->fd > 0) close(k->fd);
}
