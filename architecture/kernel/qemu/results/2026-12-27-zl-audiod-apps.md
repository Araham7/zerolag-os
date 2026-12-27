# 2026-12-27: zl-audiod: apps ki awaaz (playback) + mixer

**Kya bana:** apps ab zl-audiod ko awaaz bhej sakti hain. App [libzl-audio](../../../services/audio/include/zl_audio.h) se apna zl-ring banati hai (`DROP_NEWEST`, 1 ms blocks), fds `/run/zl/audio-play.sock` pe deti hai, aur zl-audiod ka RT speaker thread har 1 ms mic + 8 apps tak ka ek-ek block mila ke, limiter laga ke bajata hai. CLI: `zl-play tone 440 2000 -12`, `zl-play raw -`. Design: [services/audio/README.md](../../../services/audio/README.md#apps-ki-awaaz-playback).

```mermaid
flowchart LR
    APP["app: zl_audio_play_write()<br/>apna ring (16 ms)"] -->|"fds ek baar, socket se"| AUD["zl-audiod play thread<br/>zl_ring_attach: seals, format jaancho"]
    APP -->|"har 1 ms ka block<br/>(shared memory)"| SPK["speaker thread (RT, 1 ms)<br/>mic + apps ka mix + limiter"]
    MIC["/hw/mic/0"] --> SPK
    SPK --> OUT["speaker / /audio/out"]
```

```sh
cd architecture/services/audio && make test          # PC: 13 tests
ZL_TEST=ring ZL_ISOL=2-3 EXTRA="zl.dur=2 zl.ringn=100000" ./run-qemu.sh   # QEMU [1g/3] + [1l/3]
```

## Natije

| Test | PC (x86-64) | QEMU arm64 TCG (emu mode: sirf naapa) |
| --- | --- | --- |
| 7. app akeli, buffer 8 ms, 1 s | 1000 blocks, 0 chup, app underruns 0, 440 Hz, peak 16384 | 993-1000 blocks, 3-8 chup, underruns 2-3 |
| 8. mic (4106) + app (8000) | peak 12052, mic ka ts bacha, drop/dup 0 | peak 12052, drop/dup 1-3 |
| 9. do apps 30000 + 30000 | peak 29490 (limit 0.9), clip 0 | wahi |
| 10. app process `kill -9` | zl-audiod zinda, slot saaf, nayi app judi | wahi |
| 11. nauvi app | `ERR why=full`, 8 apps chalti rahi | wahi |
| 12. galat format ka ring, bina fds | `ERR why=bad`, crash nahi | wahi |
| Baaki 1-6, 13 (mic, limiter, zl-hwd crash, token, SIGTERM) | pass, ASan bhi | pass |

Poore stack ([1l/3], producers RT CPUs pe) mein ek app (`zl-play`, normal priority, housekeeping CPU, buffer 16 ms) ne 3 s 440 Hz mic ke saath bajaya: **app underruns 0**, 3000 blocks mile. Mic ke xruns (38 / 5859) pehle jaise hi TCG ke hain (speaker thread ka wake p99 6.4 ms).

## Kya seekha

- **App ki ghadi zl-audiod se:** zl-audiod reliable reader hai, isliye ring bhara = app rukti hai. `zl-play` ne 3000 ms awaaz theek 3.00 s mein bheji, bina khud ka timer.
- **Buffer = latency:** app ka ring size hi uski buffer latency hai (`queued_ms` 8 ya 15). Game/call ke liye 4-8 ms, music ke liye 32+ ms.
- **Kharab app baaki ko nahi rokti:** underrun sirf us app ka, aur toote ring wali app ka slot chhod diya jaata hai. Speaker thread kabhi lock ya syscall pe nahi rukta.
- Asli number arm64 hardware pe. Aage: har app ka volume, stereo, resampling, ALSA mmap.

## Baad mein joda: har app ka volume (27 Dec)

- App apne socket pe `VOLUME db=-6` bhejti hai (`zl_audio_play_volume`), ya volume control naye connection se `VOLUME id=3 db=-6` (`zl_audio_volume_by_id`, `zl-play volume 3 -6`). `-96` ya kam = mute, `+12` dB tak.
- Speaker thread naya gain ek block (1 ms, 48 frames) mein dheere laata hai, isliye volume badalne pe click nahi. Gain mix se pehle lagta hai, limiter poore mix pe.
- Test 8 (PC + ASan + QEMU): 16384 ke tone pe -6 dB = peak 8211, -20 dB = 1638, mute = 0, doosre connection se id pe 0 dB = 16384, anjaan id = `ENOENT`. Halat file ki app line mein `gain_db`.
- Ek QEMU run mein 4 purane timing tests fail hue (zl-hw ka 100 Hz rate, app kill ka halat file padhna, 1.5 s mein 796 blocks), kyunki us waqt emulator dheema chala; agle run mein sab pass. App kill test ab halat file (500 ms pe likhi) ka intezaar karta hai. PC pe 8 mein se 1 run mein test 7 (bina RT priority) ek underrun se fail hua.
