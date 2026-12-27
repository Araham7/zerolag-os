/* zl_cap.h: libzl-cap: zl-capd (ijazat ke tokens) ka client, verifier aur admin API.
 *
 * Token ek file descriptor hai: zl-capd ek socketpair banata hai, ek end apne paas rakhta hai aur
 * doosra app ko deta hai. App ise bana ya guess nahi kar sakti (kernel ki guarantee). Broker (zl-hwd)
 * OPEN ke saath aaya token fd zl-capd ko bhejta hai; zl-capd fstat (st_dev, st_ino) se apni table
 * mein dhoondh ke batata hai: kis uid ka, kis node ke liye, kaunse kaam (verbs), kitna rate, kab tak.
 *
 *   app ----CAP_REQ "/hw/mic"----> zl-capd   (policy: user ne haan bola?)
 *   app <---CAP_GRANT + token fd--
 *   app ----OPEN + token fd------> broker ----CAP_VERIFY + fd + uid----> zl-capd
 *                                  broker <---CAP_OK (ya EPERM/ERANGE/EKEYEXPIRED/EKEYREVOKED)
 *   admin: zl-cap revoke UID NODE -> zl-capd -> har broker ko CAP_REVOKE event -> stream band
 *
 * Design: docs/architecture.md "Layer 9", architecture/ring/zl-ring.md "zl-capd ka hook".
 */
#ifndef ZL_CAP_H
#define ZL_CAP_H

#include <stdint.h>
#include <stddef.h>
#include <sys/types.h>

#ifdef __cplusplus
extern "C" {
#endif

#define ZL_CAP_READ    (1u << 0)
#define ZL_CAP_STREAM  (1u << 1)
#define ZL_CAP_WRITE   (1u << 2)
#define ZL_CAP_CONFIG  (1u << 3)

#define ZL_CAP_APP_SOCK     "/run/zl/cap.sock"          /* sab apps (0666) */
#define ZL_CAP_VERIFY_SOCK  "/run/zl/cap-verify.sock"   /* sirf brokers/admin (0600 + uid list) */

struct zl_cap_grant {
	uint64_t token_id;
	uint32_t verbs, max_rate_hz;
	uint32_t expires_ms;         /* kitni der aur (0 = jab tak app chale) */
};

/* app: token maango. 0 ya -errno (-EPERM ijazat nahi, -ERANGE rate zyada). *token_fd app ka. */
int  zl_cap_request(const char *sock, const char *node, uint32_t verbs, uint32_t rate_hz,
                    int *token_fd, struct zl_cap_grant *g, char *reason, size_t reason_cap);

/* broker: zl-capd se ek lambi connection (revoke events bhi isi pe aate hain) */
struct zl_cap_verifier;
int  zl_cap_verifier_connect(const char *sock, struct zl_cap_verifier **out);
/* 0 = token sahi; -EPERM (anjaan/chori/galat node/verbs), -ERANGE, -EKEYEXPIRED, -EKEYREVOKED, -ECONNRESET */
int  zl_cap_verify(struct zl_cap_verifier *v, int token_fd, uid_t uid, const char *node,
                   uint32_t verbs, uint32_t rate_hz, struct zl_cap_grant *g, char *reason, size_t reason_cap);
/* revoke event (bina ruke): 1 = mila (uid, node; node "" = sab), 0 = nahi, -ECONNRESET = zl-capd gaya */
int  zl_cap_verifier_next_revoke(struct zl_cap_verifier *v, uid_t *uid, char *node, size_t node_cap);
int  zl_cap_verifier_fd(const struct zl_cap_verifier *v);
void zl_cap_verifier_close(struct zl_cap_verifier *v);

/* admin (uid 0): user ne ijazat waapas li. *count = kitne tokens band hue */
int  zl_cap_revoke(const char *sock, uid_t uid, const char *node, int *count);

/* zl-ring server ka authorize hook (ctx = struct zl_cap_verifier *). READ|STREAM maangta hai. */
struct zl_peer;
int  zl_cap_ring_authorize(void *ctx, const struct zl_peer *peer, const char *node, uint32_t rate_hz, int token_fd,
                           char *reason, size_t reason_cap);

/* zl-capd daemon (src/zl_capd.c); zl-capd.c sirf ise bulata hai */
int  zl_capd_main(int argc, char **argv);

#ifdef __cplusplus
}
#endif
#endif
