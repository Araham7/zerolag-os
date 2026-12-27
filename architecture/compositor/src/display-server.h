/* display-server.h: zl-compositor ka zl-display protocol wala hissa (apps se baat).
 *
 * Apps socket se judte hain, surface banate hain, apne memfd buffer dete hain,
 * aur commit karte hain. Server commit aate hi badla hissa "scene" tasveer mein
 * likh deta hai (z-order ke saath), aur compositor ko batata hai ki screen ka
 * kaunsa hissa badla. Flip ke baad FRAME_DONE, aur touch focused surface ko.
 */
#ifndef ZL_DISPLAY_SERVER_H
#define ZL_DISPLAY_SERVER_H

#include <poll.h>
#include <stdint.h>

#include "input.h"

#define ZL_SRV_MAX_CLIENTS  8
#define ZL_SRV_MAX_SURFACES 16
#define ZL_SRV_MAX_PENDING  64

struct zl_image { uint32_t *px; uint32_t w, h, stride; };   /* stride pixels mein */

struct zl_srv_buffer { uint32_t *px; uint64_t size; uint32_t stride; int valid; };

struct zl_srv_surface {
	int used, client;
	uint32_t id;
	int32_t x, y; uint32_t w, h;
	struct zl_srv_buffer buf[2];
	int cur;                       /* abhi dikh raha buffer, -1 = abhi kuch commit nahi hua */
	int frame_pending;             /* is frame ke flip pe FRAME_DONE bhejna hai */
};

struct zl_srv_client { int fd; int hello; };

/* Screen ka badla hissa: compositor ise dono scanout buffers ki "restore" list mein daalta hai. */
typedef void (*zl_damage_fn)(void *ctx, int x, int y, int w, int h);

struct zl_server {
	int listen_fd;
	char path[108];
	struct zl_srv_client cl[ZL_SRV_MAX_CLIENTS];
	struct zl_srv_surface sf[ZL_SRV_MAX_SURFACES];
	uint32_t next_id;
	struct zl_image *scene;        /* jahan surfaces jodi jaati hain */
	const struct zl_image *base;   /* background (surfaces ke neeche) */
	uint64_t period_ns;
	zl_damage_fn damage; void *damage_ctx;
	int focus;                     /* jis surface ko touch ja raha hai (index), -1 = koi nahi */
	int was_down;
	/* "touch -> app -> screen" naapne ke liye: commit ke input time */
	uint64_t pend_ts[ZL_SRV_MAX_PENDING]; int npend;     /* abhi compose nahi hue */
	uint64_t frame_ts[ZL_SRV_MAX_PENDING]; int nframe;   /* is frame mein compose hue */
	unsigned commits, clients_seen;
};

int  zl_server_open(struct zl_server *s, const char *path, struct zl_image *scene,
                    const struct zl_image *base, uint64_t period_ns, zl_damage_fn fn, void *ctx);
/* pfd mein listen + client fds daalo; kitne daale. */
int  zl_server_pollfds(const struct zl_server *s, struct pollfd *pfd, int max);
/* Jin fds pe kuch aaya unhe sambhalo (accept, messages). */
void zl_server_handle(struct zl_server *s, const struct pollfd *pfd, int n);
/* Har naye touch/pointer report pe: focused surface ko INPUT bhejo. */
void zl_server_input(struct zl_server *s, const struct zl_pointer *p);
/* Frame compose hone se theek pehle: ab tak ke commits is frame mein gaye. */
void zl_server_frame_begin(struct zl_server *s);
/* Flip hone ke baad: FRAME_DONE bhejo; is frame ke commit input times lat[] mein (max cap). */
int  zl_server_flipped(struct zl_server *s, uint64_t ts_flip, uint32_t seq, uint64_t *lat, int cap);
int  zl_server_has_surfaces(const struct zl_server *s);
void zl_server_close(struct zl_server *s);

#endif
