# 2026-12-27: zl-compositor v0, QEMU mein pehli window

**Kya test hua:** `zl-compositor` ne seedhe DRM/KMS ioctl se (bina libdrm) virtio-gpu screen li, atomic commit se mode set kiya, aur do buffer baari baari 300 frame tak screen pe bheje. Har frame ka flip time kernel ke page-flip event se liya.

**Setup:** laptop/cloud x86 pe QEMU TCG, `-M virt -cpu max -smp 2`, `-device virtio-gpu-pci`. Kernel `zl/7.3.y` (7.3.11) PREEMPT_RT, `zl-base.config` + [`compositor.config`](../compositor.config).

**Chalaya:**

```sh
./build-ui-kernel.sh
BUSYBOX_BIN=/path/busybox-arm64-static ./build-ui-initramfs.sh
FRAMES=300 ZL_SHOT=$HOME/zl-work/shot.png ./run-ui-qemu.sh
```

**Nateeja (serial log):**

```text
[    3.419881] [drm] Initialized virtio_gpu 0.1.0 for 0000:00:02.0 on minor 0
[    3.623404] Console: switching to colour frame buffer device 160x50
[    3.685459] virtio-pci 0000:00:02.0: [drm] fb0: virtio_gpudrmfb frame buffer device
== zl-ui test: kernel 7.3.11-ge2d66c481ba4
zl-compositor: display 1280x800 @ 74.993 Hz, crtc 40, plane 35
frame 60: ts_flip 7.593095 s
frame 120: ts_flip 8.393161 s
frame 180: ts_flip 9.193226 s
frame 240: ts_flip 9.993292 s
frame 300: ts_flip 10.793358 s
summary: 300 flips in 3.987 s, avg 13.334 ms, min 13.334 ms, max 13.335 ms, missed vblank 0 (period 13.335 ms)
ZL-COMP-OK
== zl-compositor exit 0
```

**Screen (aakhri frame, QEMU `screendump`):**

![zl-compositor v0](2026-12-27-first-window.png)

**Matlab:**

- Poora DRM path chal gaya: connector, CRTC, primary plane, dumb buffer, mode blob, atomic modeset, aur har frame non-blocking flip + event.
- 300 mein se 300 flip, koi missed vblank nahi.
- 13.33 ms ka barabar period QEMU ka nakli vblank timer hai (virtio-gpu ka 75 Hz mode). Ye asli panel ka number nahi, sirf ye dikhata hai ki flip loop sahi hai.
