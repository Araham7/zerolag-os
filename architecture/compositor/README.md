# compositor/: Layer 6, zl-compositor (display + input)

Seedha DRM/KMS pe, sirf yahi `/dev/dri/card0` ka master. Har frame ki deadline agla vblank, aur har frame touch-to-flip latency naapna. Touch input bhi yahin, kyunki touch aur display ek hi latency chain ke do sire hain.

## UI ka poora raasta (faisla 2026-12-27)

Araham ne teeno toolkit chune, ek ke baad ek, sab isi compositor ke upar:

1. **zl-ui (apna, C mein):** pehle. System UI (launcher, status bar, settings) isi se.
2. **LVGL:** doosra. zl-compositor ka ek client backend, taaki taiyaar touch widgets bhi chal sakein.
3. **Qt / Flutter:** teesra. Araham ne (2026-12-27) seedha plugin chuna, Wayland bridge nahi: Qt ke liye QPA plugin, Flutter ke liye apna embedder, dono seedha zl-display pe. Laptop/QEMU mein software rendering, phone pe Adreno GPU (Mesa freedreno).

Laptop pe GPU ki zaroorat nahi: QEMU ka virtio-gpu sirf screen deta hai, pixel CPU se likhe jaate hain. GPU wali baat phone (SDM845 ka Adreno 630) ke liye hai, baad mein.

```mermaid
flowchart TB
    subgraph APPS["Apps"]
        ZUI["zl-ui apps (C)"]
        LV["LVGL apps"]
        QF["Qt / Flutter apps"]
    end
    WB["Wayland bridge (baad mein)"]
    PROTO["zl-display protocol (zl-ring pe)"]
    COMP["zl-compositor: frame scheduler + input routing"]
    KMS["DRM/KMS atomic: planes, page flip"]
    EVD["evdev: touch, mouse, buttons"]
    ZUI --> PROTO
    LV --> PROTO
    QF --> WB --> PROTO
    PROTO --> COMP
    EVD --> COMP
    COMP --> KMS
```

## Ab tak kya hua

| Kaam | Halat | Kahan |
|---|---|---|
| v0: DRM/KMS atomic, double buffer, har frame ka flip time (bina libdrm) | ho gaya (QEMU TCG): 300/300 flip, 0 missed vblank | [`src/`](src/), [result](qemu/results/2026-12-27-first-window.md) |
| Touch/mouse (evdev) screen tak, touch se flip time | ho gaya (QEMU TCG): touch aur tablet dono, 600/600 flip, touch->flip p50 ~20 ms (1.5 frame) | [`src/input.c`](src/input.c), [result](qemu/results/2026-12-27-touch-input.md) |
| Frame scheduler (vblank - margin pe jaagna) + damage tracking + SCHED_FIFO/CPU pin | ho gaya (QEMU TCG): render 12 se 1 ms, touch->flip max 25.7 se 17.8 ms, 0 deadline miss (margin 5 ms) | [`src/frame-scheduler.c`](src/frame-scheduler.c), [result](qemu/results/2026-12-27-frame-scheduler.md) |
| `zl-display` protocol v0 + `libzl-display` + pehla app (drawing demo) | ho gaya (QEMU TCG): touch->app->flip p50 12.6 ms, 301 touch app tak, 295 commits | [`protocol/`](protocol/README.md), [result](qemu/results/2026-12-27-zl-display-app.md) |
| zl-ui toolkit v0 (`libzl-ui`): text, label, button, slider, toggle, column layout | ho gaya (QEMU TCG): Settings screen touch se chali, touch->app->flip p50 12.5 ms | [`ui/`](ui/README.md), [result](qemu/results/2026-12-27-zl-ui.md) | |
| LVGL 9.6.1 zl-display ke app ki tarah (`zl-lvgl`) | ho gaya (QEMU TCG): slider, switch, button touch se; touch->app->flip p50 15.0 ms | [`lvgl/`](lvgl/README.md), [result](qemu/results/2026-12-27-lvgl.md) |
| Boot splash: `--splash` logo pehle frame se, kernel console screen se hata | ho gaya (QEMU TCG): black -> logo -> app, koi flicker nahi | [result](qemu/results/2026-12-27-boot-splash.md), [logo](../../docs/logo.md) |
| Qt 6 seedha zl-display pe (`qzldisplay` QPA plugin) | ho gaya (QEMU TCG): Qt Widgets Settings touch se, p50 25.6 ms | [`qt/`](qt/README.md), [result](qemu/results/2026-12-27-qt.md) |
| Flutter seedha zl-display pe (`zl-flutter` embedder) | ho gaya (QEMU TCG): Flutter Settings touch se sahi chali; debug (JIT) engine emulator mein dheema (~4.5 s), release engine baaki | [`flutter/`](flutter/README.md), [result](qemu/results/2026-12-27-flutter.md) |

## Folders

- [`src/`](src/): zl-compositor ka code. `kms.c` (DRM/KMS), `input.c` (evdev touch/mouse), `frame-scheduler.c` (kab frame banana), `display-server.c` (apps ke liye zl-display), `zl-compositor.c` (event loop, damage tracking, latency). `make` se static arm64 binary.
- [`qemu/`](qemu/README.md): QEMU mein virtio-gpu screen ke saath test.
- [`frame-scheduler/`](frame-scheduler/)
- [`input/`](input/)
- [`protocol/`](protocol/README.md): zl-display protocol, `libzl-display`, aur `zl-display-demo` app.
- [`ui/`](ui/README.md): zl-ui toolkit (`libzl-ui`) aur `zl-ui-demo` app.
- [`lvgl/`](lvgl/README.md): LVGL ko zl-display pe chalane wala `zl-lvgl` app.
- [`qt/`](qt/README.md): Qt 6 ka `qzldisplay` QPA plugin aur `zl-qt-demo`.
- [`flutter/`](flutter/README.md): Flutter ka apna embedder `zl-flutter` aur demo app.
- [`render/`](render/)

Pura design: [`docs/architecture.md`](../../docs/architecture.md), section "Layer 6: zl-compositor (display + input)".

Wapas: [architecture/](../README.md)
