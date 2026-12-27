/* zl_audio.h: libzl-audio: app se zl-audiod ko awaaz bhejna (playback).
 *
 * App apna zl-ring banata hai (DROP_NEWEST, 48 kHz mono, har sample = 1 ms ka block, 48 frames) aur uske fds
 * (data + reader page) socket pe zl-audiod ko deta hai. zl-audiod us ring ka reliable reader hai: har 1 ms
 * ek block leta hai aur mic + baaki apps ke saath milata hai. Ring bhara = app ko ruk ke likhna hai
 * (zl_audio_play_write intezaar karta hai), isliye app zl-audiod ki ghadi se chalti hai.
 * Socket band (app band ya crash) = stream khatam. App ki buffer latency = slots ms (chhota = kam latency,
 * par app ko waqt pe likhna hoga).
 *
 * Protocol (/run/zl/audio-play.sock, SOCK_SEQPACKET): "PLAY name=N [gain_db=G]" + SCM_RIGHTS[data_fd, page_fd]
 *   -> "OK id=3" (ab app reader activate kare) | "ERR why=full|bad reason=..."
 *   usi socket pe baad mein: "VOLUME db=-6" (jawab nahi; ek block = 1 ms mein dheere badalta, click nahi)
 *   naya connection (bina fds, jaise volume control): "VOLUME id=3 db=-6" -> "OK" | "ERR ..."
 *   db <= -96 = mute, +12 dB tak
 */
#ifndef ZL_AUDIO_H
#define ZL_AUDIO_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
#define ZL_AUDIO_PLAY_SOCK "/run/zl/audio-play.sock"
#define ZL_AUDIO_MAX_APPS  8
#define ZL_AUDIO_FRAMES    48            /* 1 ms @ 48 kHz */

struct zl_audio_play;
/* slots: ring ke blocks (ms), 2 ki power, 4 .. 1024 (0 = 64). 0 ya -errno (-ECONNREFUSED, -EBUSY full) */
int  zl_audio_play_open(const char *sock, const char *name, uint32_t slots, struct zl_audio_play **out, char *why, int why_cap);
/* channels: 1 mono, 2 stereo (L R interleaved). zl-audiod dono leta hai; mono app dono speakers pe bajti hai */
int  zl_audio_play_open_ch(const char *sock, const char *name, uint32_t slots, int channels, struct zl_audio_play **out,
                           char *why, int why_cap);
/* ek block: 48 frames = channels * 48 samples. Jagah na ho to wait_ms tak ruko.
 * 0, -EAGAIN (abhi bhi bhara), -EPIPE (zl-audiod gaya) */
int  zl_audio_play_write(struct zl_audio_play *p, const int16_t *frames, int wait_ms);
int  zl_audio_play_channels(const struct zl_audio_play *p);
/* ring mein kitne block baaki (abhi bajne hain) */
uint32_t zl_audio_play_queued(const struct zl_audio_play *p);
/* apna volume (dB); -96 ya kam = mute */
int  zl_audio_play_volume(struct zl_audio_play *p, float db);
/* doosri app ka volume uske id se (status file ki "app ID ..." line) */
int  zl_audio_volume_by_id(const char *sock, uint32_t id, float db);
void zl_audio_play_close(struct zl_audio_play *p);
#ifdef __cplusplus
}
#endif
#endif
