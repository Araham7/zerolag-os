<p align="center"><img src="assets/logo/zerolag-os-logo-256.png" width="160" alt="ZeroLag OS logo"></p>

# ZeroLag OS

ZeroLag OS ek Linux-kernel based real-time OS hai mobile phones ke liye. Iska usool hai "jitna ho sake utna fast" nahi, balki "har kaam apni deadline pe".

Kernel mainline Linux ka fork rahega (PREEMPT_RT on), aur uske upar ka har hissa (init, hardware layer, IPC, display server, app model, security) scratch se likha jaayega.

> Status: Phase 0 chal raha hai. Kernel ka QEMU wala hissa ban gaya (neeche "Ab tak kya hua"); userspace (zl-ring, zl-init, zl-hwd) abhi shuru nahi hua.

## Design rules

1. **Deadline pehle, throughput baad mein:** har service aur app apna latency budget batata hai, aur OS usi hisaab se CPU, priority aur memory deta hai.
2. **CPU do hisson mein:** kuch cores sirf real-time kaam ke liye (touch, audio, sensors, display), baaki normal kaam ke liye.
3. **Ek hi hardware model:** har sensor, pin, camera, mic ek node hai (`/hw/gyro`, `/hw/gpio/12`). Naya phone matlab naya board package, upar ka code same.
4. **Har data pe timestamp:** ek hi monotonic clock ka nanosecond timestamp, taaki latency hamesha naapi ja sake.
5. **Zero copy, zero surprise:** data shared memory ring buffers mein chalta hai, hot path pe koi malloc ya page fault nahi.

## Layers

```mermaid
flowchart TB
    L10["Layer 10: zl-linkd (phone se PC tak low-latency data)"]
    L9["Layer 9: zl-capd (capability tokens, security)"]
    L8["Layer 8: App model, RT contracts, zl-admitd"]
    L7["Layer 7: Media services (audio, sensors, camera, GPS)"]
    L6["Layer 6: zl-compositor (DRM/KMS display + input)"]
    L5["Layer 5: zl-ring IPC (zero-copy ring buffers)"]
    L4["Layer 4: Hardware Tree /hw (zl-hwd)"]
    L3["Layer 3: zl-init (PID 1, latency budgets)"]
    L2["Layer 2: Board package aur drivers (DTS, hwmap.toml)"]
    L1["Layer 1: zl-kernel (mainline fork + PREEMPT_RT)"]
    L0["Layer 0: Boot chain"]
    L10 --> L9 --> L8 --> L7 --> L6 --> L5 --> L4 --> L3 --> L2 --> L1 --> L0
```

## Roadmap

```mermaid
flowchart LR
    P0["Phase 0: laptop / QEMU"] --> P1["Phase 1: phone bring-up"]
    P1 --> P2["Phase 2: RT kernel"]
    P2 --> P3["Phase 3: rootfs + zl-init"]
    P3 --> P4["Phase 4: drivers + /hw"]
    P4 --> P5["Phase 5: display"]
    P5 --> P6["Phase 6: PC link"]
    P6 --> P7["Phase 7: contracts + security"]
    P7 --> P8["Phase 8: camera, WiFi, GPS, modem"]
    P8 --> P9["Phase 9: updates, power, doosra phone"]
```

Har phase ke aakhir mein ek gate hai, jo pass hue bina aage nahi badhna. Phase 0 mein phone ki zaroorat nahi.

## Ab tak kya hua (2026-12-27)

| Kaam | Halat | Kahan |
|---|---|---|
| zl-kernel `zl/7.3.y`: Linux 7.3.11 + chune hue upstream fixes (authors wahi) | ho gaya | [`Araham7/zl-kernel`](https://github.com/Araham7/zl-kernel) |
| arm64 PREEMPT_RT build + QEMU boot + cyclictest | ho gaya (QEMU TCG) | [`architecture/kernel/qemu/`](architecture/kernel/qemu/README.md) |
| RT cores alag (`isolcpus`, `nohz_full`, `rcu_nocbs`) + osnoise/timerlat test | ho gaya (QEMU TCG): CPU 2-3 pe 30 s mein IRQ ~29,000 se 2-6 | [result](architecture/kernel/qemu/results/2026-12-27-rt-cores-noise.md) |
| SCHED_DEADLINE test (`zl-dltest`): admission, affinity, overrun, idle + load | ho gaya (QEMU TCG): CPU 2-3 pe 2 ms / 10 ms ke 9 task mile, 10th mana; miss ke number TCG ke | [result](architecture/kernel/qemu/results/2026-12-27-sched-deadline.md) |
| CPU 2 aur 3 ka alag DL hisaab (cgroup v2 cpuset partition `root`, `zl.test=part`) | ho gaya (QEMU TCG): har CPU pe 4 audio task, 5th mana; DL task ek CPU pe pin; `isolcpus=domain` ke saath partition nahi banta, isliye boot line se `domain` hataya | [result](architecture/kernel/qemu/results/2026-12-27-cpuset-partition.md) |
| Partition ke saath CPU 2-3 ka noise + kernel ke background kaam CPU 0-1 pe (`zl.hkfix=1`) | ho gaya (QEMU TCG): bina fix 51 kernel threads CPU 2-3 pe ja sakte the, IRQ 5 se 171-533; fix ke baad IRQ 3-30, threads 2-9; DL test fix ke saath bhi sahi | [result](architecture/kernel/qemu/results/2026-12-27-partition-noise.md) |
| Audio IRQ thread (FIFO) + DL task ek CPU pe (`zl.test=irq`) | ho gaya (QEMU TCG): same CPU pe DL ke saath IRQ thread p99 0.9 se 5.6 ms; DL doosre CPU pe ho to koi asar nahi. IRQ threads aur bhaari DL alag CPU pe | [result](architecture/kernel/qemu/results/2026-12-27-irq-thread-dl.md) |
| `zl-rtsetup`: RT CPU setup ka pehla asli C program (zl-init ka hissa) | ho gaya (QEMU TCG): partition, background kaam aur IRQ housekeeping pe, har kadam check; teeno pichhle test ke nateeje wahi; galat boot line pe saaf FAIL | [code](architecture/init/rtsetup/README.md), [result](architecture/kernel/qemu/results/2026-12-27-zl-rtsetup.md) |
| zl-compositor v0: DRM/KMS atomic, double buffer, flip time (C, bina libdrm) | ho gaya (QEMU TCG, virtio-gpu): screen pe window, 300/300 flip, 0 missed vblank | [code](architecture/compositor/README.md), [result](architecture/compositor/qemu/results/2026-12-27-first-window.md) |
| zl-compositor v0.2: touch aur mouse (evdev, bina libinput) screen pe dot, touch se flip time | ho gaya (QEMU TCG, virtio-multitouch + tablet): 600/600 flip, touch->flip p50 ~20 ms (abhi 1.5 frame, frame scheduler se ghatega) | [result](architecture/compositor/qemu/results/2026-12-27-touch-input.md) |
| zl-compositor frame scheduler + damage tracking | ho gaya (QEMU TCG): touch->flip p50 20 se 12.4 ms, max 25.7 se 17.8 ms, 0 deadline miss | [result](architecture/compositor/qemu/results/2026-12-27-frame-scheduler.md) |
| zl-display protocol v0 + `libzl-display` + pehla app (drawing demo) | ho gaya (QEMU TCG): app ki window, touch app tak, touch->app->flip p50 12.6 ms | [protocol](architecture/compositor/protocol/README.md), [result](architecture/compositor/qemu/results/2026-12-27-zl-display-app.md) |
| zl-ui toolkit v0 (`libzl-ui`, C, bina library): text, button, slider, toggle | ho gaya (QEMU TCG): Settings screen touch se chali | [ui](architecture/compositor/ui/README.md), [result](architecture/compositor/qemu/results/2026-12-27-zl-ui.md) |
| LVGL 9.6.1 tumhare compositor pe (`zl-lvgl`) | ho gaya (QEMU TCG): wahi Settings test, touch->app->flip p50 15.0 ms | [lvgl](architecture/compositor/lvgl/README.md), [result](architecture/compositor/qemu/results/2026-12-27-lvgl.md) |
| **zerolag-ui**: apna poora UI toolkit (LVGL jaisa, bina kisi ke code ke), alag repo | v0.1.0 ho gaya (PC pe): 60 widgets, LVGL 9.6.1 se har test mein tez (touch 2.4-4.1x), ZeroLag port stand-in compositor pe chala; ESP32/STM32/Arduino/Uno lite bhi; asli board pe abhi nahi chala | [`Araham7/zerolag-ui`](https://github.com/Araham7/zerolag-ui) |
| Logo + boot splash (kaali screen se seedha logo, bina flicker) | ho gaya (QEMU TCG): pehle kernel console + penguin ~7 s, ab black -> logo -> app | [logo](docs/logo.md), [result](architecture/compositor/qemu/results/2026-12-27-boot-splash.md) |
| Qt 6 seedha compositor pe (`qzldisplay` plugin, Wayland nahi) | ho gaya (QEMU TCG): Qt Widgets touch se chale | [qt](architecture/compositor/qt/README.md), [result](architecture/compositor/qemu/results/2026-12-27-qt.md) |
| Flutter seedha compositor pe (`zl-flutter`, apna embedder) | ho gaya (QEMU TCG): Flutter Settings touch se sahi chali; abhi debug engine, emulator mein dheema; release engine baaki | [flutter](architecture/compositor/flutter/README.md), [result](architecture/compositor/qemu/results/2026-12-27-flutter.md) |
| Asli latency number (arm64 KVM ya phone) | baaki | |
| `zl-rt-power`, power policy | baaki | |
| `zl-init`: PID 1 ka pehla version (C) | ho gaya (QEMU TCG): mounts, boot pe zl-rtsetup, main program, orphans saaf (0 zombie), respawn, power off; galat boot line pe bhi boot chalta hai | [code](architecture/init/zl-init/README.md), [result](architecture/kernel/qemu/results/2026-12-27-zl-init.md) |
| `zl-init` services: manifest files se services | ho gaya (QEMU TCG): `after` order, CPU/cgroup, DL/FIFO budget, kernel mana kare to `refused`, overrun ginti, crash pe restart, cycle pe `blocked` | [result](architecture/kernel/qemu/results/2026-12-27-zl-init-services.md) |
| `zl-init`: service "ready" ke baad budget + memory lock | ho gaya (QEMU TCG): 300 ms taiyaari wali service strict mode mein bachi (purane tareeke se turant marti), memory lock check, ready timeout | [result](architecture/kernel/qemu/results/2026-12-27-zl-init-ready.md) |
| `zl-ctl`: zl-init ka control socket | ho gaya (QEMU TCG): `status`, `start`, `stop`, `restart`; stop ke baad restart nahi, bhare CPU pe `ERR`, socket sirf root | [result](architecture/kernel/qemu/results/2026-12-27-zl-ctl.md) |
| `zl-init` watchdog | ho gaya (QEMU TCG): atki service 500 ms mein band, restart niyam laga; DL service ke saath bhi chala, galat kill 0 | [result](architecture/kernel/qemu/results/2026-12-27-zl-init-watchdog.md) |
| `libzl-ring` pehla hissa (shared memory ring, bina lock) | ho gaya (PC + QEMU arm64): 10/10 tests pass, 4 readers, overwrite/drop policies, futex/spin wait; QEMU TCG 1 kHz spin p50 3.1 µs (emulator number) | [result](architecture/kernel/qemu/results/2026-12-27-zl-ring.md) |
| zl-ring control socket (M4) | ho gaya (PC + QEMU arm64): TLV protocol, fds `SCM_RIGHTS` se, uid/gid ijazat, dushman clients ke tests (fuzz, spam, bheed), fd leak 0, `kill -9` pe readers 23 ms mein free | [result](architecture/kernel/qemu/results/2026-12-27-zl-ring-ctl.md) |
| zl-ring crash handling (M6) | ho gaya (PC + QEMU arm64): broker `kill -9` pe app khud wapas judi (gap ~0.4 s, isme 0.2 s restart), naya ring (MOVED) pe bina reconnect, adhoora sample kabhi nahi, 4/4 apps wapas | [result](architecture/kernel/qemu/results/2026-12-27-zl-ring-crash.md) |
| `zl-capd`: ijazat ke tokens (mic, camera ...) | ho gaya (PC + QEMU arm64): 8/8 tests; chori ka/nakli token mana, rate bhi ijazat, 1 s muddat pe stream band, revoke ke 21 ms mein stream band | [result](architecture/kernel/qemu/results/2026-12-27-zl-capd.md) |
| `zl-hwd`: /hw tree, sim board (gyro, accel, light, proximity, gps, mic) aur `zl-hw` CLI | ho gaya (PC + QEMU arm64): 9/9 tests; 1 kHz gyro gap ke bina, 100 Hz apps ek hi ring share (decimation), mic bina token mana, revoke ke 17 ms mein band | [result](architecture/kernel/qemu/results/2026-12-27-zl-hwd.md) |
| `zl-audiod`: mic -> gain + limiter -> speaker, 1 ms period (sim) | ho gaya (PC + QEMU arm64): 7/7 tests; PC pe xrun 0, mic se speaker 1.2 ms (prefill 2); zl-hwd crash pe chup aur ~0.3 s mein awaaz wapas; QEMU TCG ka 1 ms number bematlab | [result](architecture/kernel/qemu/results/2026-12-27-zl-audiod.md) |
| `zl-sensord`: gyro + accel -> `/hw/orientation` (Madgwick) | ho gaya (PC + QEMU arm64): 5/5 tests; roll/pitch error max ~0.2 deg, sirf gyro se 12x behtar; zl-hwd crash ke baad bhi sahi | [result](architecture/kernel/qemu/results/2026-12-27-zl-sensord.md) |
| `zl-admitd`: RT contract admission (CPU budget, hardware rate, thermal, counter-offer, kernel pe `SCHED_DEADLINE`) | ho gaya (PC + QEMU arm64): 8/8 tests; har RT CPU 0.95, kernel ke saath 8 apps ko DL mila aur kernel ka `EBUSY` saaf `DENY` bana | [result](architecture/kernel/qemu/results/2026-12-27-zl-admitd.md) |
| `zl-ctl latency`: poore system ki latency ek jagah (sensors, fusion, audio, admission, services) | ho gaya (PC + QEMU arm64): poora stack saath chala ke 8/8 checks; QEMU pe TCG ki der aur xruns `!!` se dikhe, zl-init ke overrun/watchdog bhi | [result](architecture/kernel/qemu/results/2026-12-27-zl-ctl-latency.md) |
| `zl-log`: RT-safe logging (libzl-log, zl-logd, zl-log CLI) | ho gaya (PC + QEMU arm64): 6/6 tests; call ~150 ns, bhara ring pe RT thread nahi rukta aur chhoote logs gine jaate; zl-audiod/zl-sensord isi se log karte | [result](architecture/kernel/qemu/results/2026-12-27-zl-log.md) |
| `zl-trace`: kernel (sched, IRQ) + daemons ke events ek timeline pe, Perfetto JSON, stats | ho gaya (PC + QEMU arm64): 7/7 tests; kernel aur userspace ek ghadi (mono) pe; QEMU trace ne dikhaya ki audio xruns zl-hwd ke mic producer ki der se hain | [result](architecture/kernel/qemu/results/2026-12-27-zl-trace.md) |
| zl-hwd producers RT CPU pe (zl-trace se mili wajah ka sudhaar) | ho gaya (QEMU arm64): audio xruns ~5x kam, mic -> speaker max 98.9 ms se 9 ms, sample p99 3.6 ms se 0.3 ms | [result](architecture/kernel/qemu/results/2026-12-27-rt-producers.md) |
| `zl-audiod` apps ki awaaz + mixer (libzl-audio, `zl-play`) | ho gaya (PC + QEMU arm64): 13/13 tests; 8 apps tak, app ka apna ring (buffer = latency), mic + apps mix + limiter, kharab/crash app baaki ko nahi rokti; PC pe app underruns 0 | [result](architecture/kernel/qemu/results/2026-12-27-zl-audiod-apps.md) |
| zl-audiod, zl-sensord apna RT contract zl-admitd se (libzl-admit `zl_admit_rt_thread`) | ho gaya (PC + QEMU arm64): QEMU mein dono `SCHED_DEADLINE` pe alag RT CPUs (2, 3), daemon band = contract khatam; zl-admitd na ho ya mana kare to `--cpu/--fifo` | [result](architecture/kernel/qemu/results/2026-12-27-daemons-admit.md) |
| zl-admitd kernel ke saare DL tasks ginta hai (zl-init services bhi) | ho gaya (QEMU arm64): CPU 3 pe bahar ka 0.4 DL task `kernel_other` dikha, 0.9 wali app ko kernel `EBUSY` ke bajaye `DENY` + offer 5500 us | [result](architecture/kernel/qemu/results/2026-12-27-admit-kernel-scan.md) |
| zl-admitd contract renegotiation (hard ke liye soft contracts apne min tak kam, phir wapas) | ho gaya (PC + QEMU arm64): kernel pe music 6 ms se 4.5 ms hua, call ko DEADLINE mila, call jaate hi music ko 6 ms wapas; 9/9 tests | [result](architecture/kernel/qemu/results/2026-12-27-admit-renegotiation.md) |
| zl-hwd recording replay (`zl-hw record`, `signal = "replay"`) | ho gaya (PC + QEMU arm64): 10/10 tests; sim se record karke replay pe zl-sensord sahi orientation deta hai | [result](architecture/kernel/qemu/results/2026-12-27-zl-hwd-replay.md) |
| threaded RT cgroups (`zl-rtsetup --threaded`): process ka sirf RT thread RT CPU pe | ho gaya (QEMU arm64): audio-spk, audio-mic, sensord-fusion DEADLINE pe RT CPUs pe, baaki threads CPU 0-1 pe, band = threads wapas | [result](architecture/kernel/qemu/results/2026-12-27-threaded-rt-cgroups.md) |
| zl-audiod har app ka volume (app khud ya volume control id se, 1 ms ramp, mute) | ho gaya (PC + QEMU arm64): 17/17 tests; -6 dB = 8211, -20 dB = 1638, mute = 0 | [result](architecture/kernel/qemu/results/2026-12-27-zl-audiod-apps.md) |
| zl-audiod stereo (`pcm_s16_48k_stereo`, `--channels 2`, `zl-play --pan`) | ho gaya (PC + QEMU arm64): 18/18 tests; sirf-baayan app pe R = 0, mono app aur mic L = R har frame; mono speaker pe (L + R) / 2 | [result](architecture/kernel/qemu/results/2026-12-27-zl-audiod-apps.md#stereo-2026-12-27) |
| Asli GPIO ka raasta: zl-hwd `gpiod` backend (buttons, hall sensor, LED), test kernel ki nakli GPIO chip pe (`config/zl-test.config`, `zl.test=gpio`) | ho gaya (QEMU arm64): 8/8 tests; 200 edges sab mile, kernel ka IRQ pal sample mein, active_low, LED SET, uid ijazat, crash pe line wapas; `zl-base.config` nahi badla | [result](architecture/kernel/qemu/results/2026-12-27-zl-hwd-gpio.md) |
| `zl-netd`: network manager (wired/virtio/USB ethernet, apna DHCP client, route, DNS) | ho gaya (PC + QEMU arm64): 10/10 tests (veth + test ka DHCP server), QEMU ke asli virtio NIC pe 10.0.2.15 70 ms mein; renew, NAK, carrier, lease khatam sab | [result](architecture/kernel/qemu/results/2026-12-27-zl-netd.md) |
| zl-netd WiFi: nl80211 se scan, khule network se judna, chhoote to khud phir judna (`zl-net scan/connect`) | ho gaya (QEMU arm64, nakli radios): 8/8; test AP 152 ms mein juda, 239 ms mein IP, AP tak UDP 20/20, AP ke nikalne pe khud wapas; WPA2 aage | [result](architecture/kernel/qemu/results/2026-12-27-zl-netd.md#wifi-nakli-radios-mac80211_hwsim-qemu-arm64-pe-88-kernel-warn-0) |
| zl-netd WiFi WPA2 (password wale network): apna 4-way handshake aur crypto, bina wpa_supplicant/OpenSSL | ho gaya (PC + QEMU arm64): crypto + handshake 18/18 (standard test vectors), WiFi 12/12; sahi password pe 285 ms mein handshake, galat pe IP nahi, encrypted raasta 20/20 | [result](architecture/kernel/qemu/results/2026-12-27-zl-netd.md#wifi-wpa2-psk-apna-4-way-handshake-aur-crypto-qemu-arm64-pe-1212--zl-wpa-test-1818-kernel-warn-0) |
| `zl-btd`: Bluetooth (kernel ka mgmt interface, bina BlueZ): power, naam, discoverable, scan, `zl-bt` | ho gaya (QEMU arm64, nakli controller `/dev/vhci`): 10/10; scan mein do devices naam aur class ke saath, controller dobara aane pe power + naam khud | [result](architecture/kernel/qemu/results/2026-12-27-zl-btd.md) |
| `zl-powerd`: contract wale RT CPU pe hi gehri neend band + frequency upar, warna battery; garmi ki chetavni (sirf maujooda sysfs, kernel code nahi) | ho gaya (PC + QEMU arm64): 8/8; contract ke ~100 ms mein badlaav sirf usi CPU pe, band pe purani values; QEMU ke asli `/sys` pe PM QoS "n/a" aur wapas | [result](architecture/kernel/qemu/results/2026-12-27-zl-powerd.md) |
| `zl-camd`: camera ke frames bina copy (dmabuf) kai apps tak; app na ho to camera band; dheema app camera nahi rokta | ho gaya (QEMU arm64, nakli camera vivid): 9/9; zl-capd token se ijazat, wapas li to turant band; 30 fps, do apps ko wahi buffer, zl-camd -> app p50 1.7 ms; asli sensor/ISP phone pe | [result](architecture/kernel/qemu/results/2026-12-27-zl-camd.md) |
| zl-admitd thermal renegotiation (garam pe soft contracts min pe, hysteresis, thanda pe wapas) | ho gaya (PC + QEMU arm64): 10/10 tests; 90 C pe music 6 ms se 2 ms, 60 C pe wapas 6 ms, hard ko kuch nahi | [result](architecture/kernel/qemu/results/2026-12-27-admit-renegotiation.md) |
| zl-ring push/pop trace events (zl-trace stats mein har ring ka push -> pop latency, Perfetto mein teer) | ho gaya (PC + QEMU arm64): 8 tests; zl-hwd se zl-sensord tak gyro p50 59 us (PC) | [result](architecture/kernel/qemu/results/2026-12-27-zl-ring-trace.md) |
| asli backends (gpiod, iio, alsa), stereo + resampling | design ho gaya, code baaki | [`docs/architecture.md`](docs/architecture.md) |

QEMU TCG ke latency number emulator ke hain, kernel ke nahi: TCG se sirf ye pakka hota hai ki config aur boot line sahi kaam karti hai.

## Docs

- [Naam rakhne ke niyam](docs/naming.md): programs, libraries, C code, options, git, docs aur version ke naam. Naam padh ke hi kaam samajh aaye.
- [Poora architecture](docs/architecture.md): har layer ka design, interfaces, build steps aur tests, repo layout, roadmap gates, limits aur risks.
