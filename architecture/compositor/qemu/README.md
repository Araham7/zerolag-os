# compositor/qemu/: zl-compositor ko QEMU mein chalana

Laptop pe phone ki screen ki jagah QEMU ka `virtio-gpu` chalta hai. GPU nahi chahiye: pixel CPU likhta hai, QEMU unhe dikha deta hai.

## Files

- `compositor.config`: kernel ke extra options (`DRM`, `DRM_VIRTIO_GPU`, `VIRTIO_INPUT`, `INPUT_EVDEV`, sab `=y`). `zl-base.config` nahi badalta, ye uske upar lagta hai.
- `build-ui-kernel.sh`: kernel ka apna `build-kernel.sh` hi chalata hai, `zl-base.config` + `compositor.config` ke saath, alag folder `~/zl-work/build-arm64-ui` mein.
- `build-ui-initramfs.sh`: busybox + `zl-compositor` + `zl-display-demo` + `zl-ui-demo` (+ `zl-lvgl`, agar LVGL source hai) ka chhota initramfs (`~/zl-work/initramfs-ui.cpio.gz`).
- `init`: sirf is test ka PID 1 (zl-init nahi). Compositor chala ke band.
- `run-ui-qemu.sh`: QEMU chalata hai. Settings: `ZL_FRAMES` (kitne frame, default 300), `ZL_HOLD` (aakhri frame kitne second rahe), `ZL_INPUT=touch|tablet|mouse|none` (QEMU ka input device, default touch), `ZL_MARGIN_US` (frame scheduler vblank se kitna pehle jaage, default 5000; 0 = band), `ZL_RT_PRIO` + `ZL_CPU` (SCHED_FIFO priority aur CPU pin), `ZL_APP=demo|ui|lvgl` (compositor `--server` ke saath; `demo` = drawing app, `ui` = zl-ui Settings screen, `lvgl` = LVGL wali Settings screen, pehle `../lvgl/fetch-lvgl.sh`; `qt` = Qt 6 Settings screen, Qt disk `/dev/vda` pe; `flutter` = Flutter Settings screen `zl-flutter` embedder pe, wahi disk), `ZL_UI_ROUNDS=N` (app pe nakli-ungli script N baar, default 1), `ZL_SPLASH=1|0` (boot logo + kernel console screen se hatana; `ZL_APP` ho to default 1), `ZL_BOOTSHOTS=DIR` (boot ke dauran har 0.2 s screen ki tasveer), `ZL_INPUT_TEST=1` (nakli touch bhej ke latency naapo), `ZL_SHOT=file.png` (aakhri frame ka screenshot), `ZL_VIEW=1` (QEMU ki window khulti hai).
- `check-boot-frames.py`: `ZL_BOOTSHOTS` ki tasveeron mein flicker dhoondhta hai (black, splash, app, ya other).
- `send-input.py`: QEMU ke QMP socket se nakli touch ya tablet events (gol raasta, 100 baar/second). `ui` mode log se widgets ki jagah padh ke slider, toggle aur button chalata hai.
- `results/`: test ke nateeje.

## Chalana

```sh
sudo apt install qemu-system-arm gcc-aarch64-linux-gnu flex bison bc libssl-dev libelf-dev cpio imagemagick
./build-ui-kernel.sh
./build-ui-initramfs.sh                      # busybox source busybox.net se
# ya pehle se bana static busybox:  BUSYBOX_BIN=/path/busybox ./build-ui-initramfs.sh
#   (Ubuntu: `apt-get download busybox-static:arm64`, phir dpkg-deb -x, usr/bin/busybox)
ZL_FRAMES=300 ./run-ui-qemu.sh                          # serial pe flip summary
ZL_FRAMES=600 ZL_INPUT_TEST=1 ./run-ui-qemu.sh          # nakli touch + touch->flip latency
ZL_APP=demo ZL_FRAMES=600 ZL_INPUT_TEST=1 ./run-ui-qemu.sh   # pehla app: touch->app->flip
ZL_APP=ui ZL_FRAMES=600 ZL_INPUT_TEST=1 ./run-ui-qemu.sh     # zl-ui Settings screen, nakli taps
ZL_APP=lvgl ZL_FRAMES=600 ZL_INPUT_TEST=1 ./run-ui-qemu.sh   # wahi test LVGL pe
ZL_APP=qt ZL_FRAMES=3000 ZL_INPUT_TEST=1 ./run-ui-qemu.sh    # wahi test Qt 6 pe (pehle ../qt/fetch-qt-sysroot.sh, ../qt/build-qt-rootfs.sh)
ZL_APP=flutter ZL_UI_ROUNDS=2 ZL_FRAMES=7000 ZL_INPUT_TEST=1 ./run-ui-qemu.sh    # Flutter pe (pehle ../flutter/fetch-flutter.sh, ../flutter/build-flutter-app.sh)
ZL_APP=ui ZL_HOLD=2 ZL_BOOTSHOTS=$HOME/zl-work/bootshots ./run-ui-qemu.sh && python3 check-boot-frames.py $HOME/zl-work/bootshots   # boot flicker test
ZL_VIEW=1 ZL_INPUT=tablet ZL_FRAMES=3000 ./run-ui-qemu.sh   # window kholo, apne mouse se dot chalao
```

Sahi chala to log mein `summary: 300 flips ... missed vblank 0` aur `ZL-COMP-OK` aata hai. Input aaya ho to `input: ... touch->flip p50 ...` aur `ZL-INPUT-OK` bhi. App ne touch ka jawab diya ho to `zl-display: touch->app->flip ...` aur `ZL-DISPLAY-OK`.

**Dhyan:** QEMU ka vblank nakli timer hai (virtio-gpu 75 Hz), isliye flip time ke number sirf loop sahi hai ya nahi ye dikhate hain, asli panel ka latency nahi.

Wapas: [compositor/](../README.md)
