# services/audio/: zl-audiod

Mic, speaker aur app streams ka mix. **Abhi kya bana hai (2026-12-27):** mic + 8 apps tak -> mix -> limiter -> speaker, 1 ms period, sim board pe (zl-hwd ka nakli mic, aur speaker ki jagah DAC jaisi 1 ms ghadi). Apps [libzl-audio](include/zl_audio.h) se awaaz bhejti hain. Asli phone pe speaker thread ALSA mmap ka period loop banega.

```mermaid
flowchart LR
    HWD["zl-hwd<br/>/hw/mic/0 (48 kHz, 1 ms blocks)"] -->|"zl-ring + zl-capd token"| MT["mic thread<br/>(zl_stream: crash pe reconnect)"]
    MT -->|"SPSC fifo<br/>prefill 2 blocks"| ST["speaker thread (RT)<br/>har 1 ms: mic ka 1 block<br/>+ har app ka 1 block"]
    APP["app (libzl-audio)<br/>apna zl-ring, DROP_NEWEST"] -->|"fds: /run/zl/audio-play.sock"| PT["play thread<br/>(attach, jaanch, saaf)"]
    PT -.->|"slot taiyaar"| ST
    APP -->|"blocks (shared memory)"| ST
    ST --> G["stereo mix (L R) + limiter<br/>mono app / mic: dono taraf"]
    G --> SPK["speaker<br/>(sim: 1 ms ghadi)"]
    G --> MON["/audio/out<br/>monitor ring"]
    ST -.->|"mic fifo khaali"| XR["xrun: mic chup,<br/>phir prefill"]
```

## Apps ki awaaz (playback)

App apna zl-ring banata hai (`DROP_NEWEST`, 48 kHz mono ya stereo, har sample 1 ms = 48 frames) aur uske fds socket pe zl-audiod ko deta hai. zl-audiod us ring ka **reliable reader** hai, isliye ring bhara ho to app ko ruk ke likhna padta hai: app apne aap zl-audiod ki ghadi se chalti hai, aur ring ka size hi app ki buffer latency hai (8 slots = 8 ms).

```c
#include "zl_audio.h"
struct zl_audio_play *p;
zl_audio_play_open(ZL_AUDIO_PLAY_SOCK, "music", 16, &p, why, sizeof why);   /* 16 ms buffer */
for (;;) zl_audio_play_write(p, frames48, 100);   /* 1 ms ka block; jagah na ho to 100 ms tak ruko */
zl_audio_play_close(p);
```

- **Speaker thread kabhi nahi rukta:** har period har app ke ring se non-blocking pop. App waqt pe nahi likh paayi = us app ka underrun (sirf uski awaaz chup, baaki chalti rahe), phir woh app dobara prefill (`--app-prefill`, default 2) karti hai.
- **App band ya crash:** socket band hote hi play thread slot ko "ja raha" karta hai; speaker thread jo bacha hai baja deta hai aur phir slot chhod deta hai; play thread ring detach karta hai. Kahin lock nahi: slot ki halat ek atomic hai (0 khaali, 1 chal raha, 2 ja raha, 3 saaf karo).
- **App par bharosa nahi:** fds `zl_ring_attach` se jaanche jaate hain (memfd seals, header, format aur schema), aur pop toote header pe `-EPROTO` deta hai: aisi app ka slot chhod diya jaata hai. Socket pe sirf wahi uid (ya root).
- **Mix:** mic x gain + saari apps float mein jodi jaati hain, phir poore mix pe limiter (0.9), isliye do zor ki apps bhi clip nahi karti.
- **Volume:** app apna (`zl_audio_play_volume(p, -6)`) ya volume control kisi bhi app ka id se (`zl_audio_volume_by_id`, `zl-play volume ID DB`). Mix se pehle, 1 ms ki ramp (click nahi), `-96` dB = mute, `+12` dB tak.
- **Stereo:** app mono (`pcm_s16_48k`) ya stereo (`pcm_s16_48k_stereo`, L R interleaved) bhej sakti hai: `zl_audio_play_open_ch(..., 2, ...)`. zl-audiod andar hamesha stereo mix karta hai; mono app aur mic dono taraf barabar jaate hain. Speaker `--channels 2` pe stereo, default `--channels 1` pe mono (L + R) / 2, taaki ek speaker wale phone pe stereo app ka koi hissa na chhoote. Limiter wahi naapta hai jo bajega.
- Abhi resampling nahi: app ko 48 kHz deni hai.

`zl-play` (CLI, libzl-trace ke saath: `ZL_TRACE_DIR` pe app ka ring trace mein, aur `zl-trace stats` app ka push -> pop dikhata hai; buffer 8 ms = p50 ~7.4 ms): `zl-play tone 440 2000 -12` (2 s, -12 dBFS), `zl-play --volume -6 tone ...`, `zl-play volume ID DB`, `zl-play raw file.s16` ya `... | zl-play raw -` (s16le 48 kHz mono), `--channels 2` (stereo; raw mein L R interleaved), `--pan -1..1` (tone baayein/daayein, equal power), `--slots N` (buffer ms), `--name`, `--sock`.

**Do threads kyun:** mic ka kaam block ho sakta hai (futex wait, zl-hwd crash pe reconnect, token maangna). Speaker thread kabhi block nahi hota: har 1 ms pe fifo se ek block leta hai. Fifo khaali = **xrun** (chup bajta hai, ginti badhti hai, phir se prefill). Fifo `prefill + 4` se zyada bhar jaaye (latency badh rahi) to purane blocks chhode jaate hain.

## Chalana

```sh
make                 # build/zl-audiod, build/zl-play, build/libzl-audio.a, build/zl-audio-test
make test            # 18 tests: zl-capd + zl-hwd (sim mic) + zl-audiod alag processes, apps test se
make asan
./build/zl-audiod --gain-db -6 --prefill 2 --cpu 3 --fifo 80
./build/zl-play tone 440 2000 -12
cat /run/zl/audio    # halat
```

Options: `--hw-sock`, `--cap-sock`, `--mic NODE|none` (default `/hw/mic/0`; `none` = sirf apps), `--out-sock` (default `/run/zl/audio.sock`), `--play-sock` (default `/run/zl/audio-play.sock`), `--app-prefill N` (default 2), `--admit-runtime-us N` (speaker thread ka contract zl-admitd se, period 1 ms, aur mila to mic thread ka bhi chhota contract 100/1000 us; 0 = mat maango; [result](../../kernel/qemu/results/2026-12-27-daemons-admit.md)), `--admit-sock`, `--status` (default `/run/zl/audio`), `--gain-db`, `--limit 0..1` (default 0.9), `--prefill N` (default 2), `--max-fill N` (default prefill + 4), `--cpu`, `--fifo`, `--no-mlock`. zl-init manifest: [`../../kernel/qemu/test-services/10-audio.toml`](../../kernel/qemu/test-services/10-audio.toml) jaisa (`zl_service_ready`, watchdog).

**Halat file (`/run/zl/audio`):**

```text
state chal_raha
mic chalu
periods 1520  played 1498  silence 2  xruns 0  dropped 0  limited 0  late_ticks 0  fifo 1  prefill 2
latency_us p50 1207 p99 1207 ...     # mic ke sample ke pal se speaker tick tak
wake_us p50 100 p99 242 ...          # speaker thread tick se kitna der jaaga
apps 1  apps_total 3  apps_refused 0  mixed 724  out_silent 302
app 3 music chal_raha played 724 underruns 0 queued_ms 8 gain_db -6.0   # har app ki ek line
```

(asli file mein har key apni line pe.)

## Tests (`make test`, arg: `CPU FIFO PREFILL MIC_CPU [emu]`)

1. mic -> speaker chalu, xruns nahi
2. latency: mic ke pal se speaker tak (prefill + 2 ms se kam), aur speaker thread ka wake
3. `/audio/out`: koi block drop/dup nahi (mic blocks ke ts 1 ms ke), -6 dB gain (peak 4106), 1 kHz tone
4. limiter: +12 dB pe peak 29490 (0.9), ek bhi sample clip nahi
5. zl-hwd `kill -9`: zl-audiod zinda, chup bajta hai (xrun gina), naye zl-hwd pe awaaz wapas, pehle block pe `ZL_F_DISCONT`
6. zl-capd nahi: mic "ijazat_nahi", sirf chup, crash nahi
7. app akeli (`--mic none`, 440 Hz, buffer 8 ms): 1 s mein 1000 blocks, ek bhi chup nahi, peak 16384, 440 Hz, app underruns 0
8. app ka volume: -6 dB = 8211, -20 dB = 1638, mute = 0, doosre connection se id pe 0 dB, anjaan id `ENOENT`
9. mic (peak 4106) + app (8000): dono mile (peak 12052), mic ka ts monitor pe bacha
10. do apps 30000 + 30000: limiter, peak 29490, clip 0
11. app wala process `kill -9`: zl-audiod zinda, slot saaf, nayi app jud jaati hai
12. 8 apps tak; nauvi ko `ERR why=full`
13. galat format ka ring aur bina fds ka PLAY: `ERR why=bad`, crash nahi
14. zl-admitd se GRANT: speaker thread grant ke CPU pe, LIST mein contract, zl-audiod band = contract khatam
15. zl-admitd DENY: wajah `rt` line mein, `--cpu/--fifo` pe chalta raha
16. zl-admitd nahi: `--cpu/--fifo` pe chalta raha
17. `SIGTERM`: saaf band, dono sockets hate

`emu` (QEMU TCG): latency, xrun aur drop sirf naape jaate hain, jaanche nahi, kyunki emulator mein thread 5-9 ms tak der se jaagta hai. Natije: [`../../kernel/qemu/results/2026-12-27-zl-audiod.md`](../../kernel/qemu/results/2026-12-27-zl-audiod.md).

**Logs:** speaker thread ka har xrun aur mic band/khula [zl-log](../../sdk/zl-log/README.md) se (RT-safe): `zl-log show --name zl-audiod`.

**Aage:** resampling (44.1 kHz apps), ALSA mmap backend, `SCHED_DEADLINE` budget, asli phone pe loopback se round-trip.

Design: [`docs/architecture.md`](../../../docs/architecture.md), "Layer 7: Media services".

Wapas: [architecture/](../../README.md)
