# compositor/qemu/: zl-compositor ko QEMU mein chalana

Laptop pe phone ki screen ki jagah QEMU ka `virtio-gpu` chalta hai. GPU nahi chahiye: pixel CPU likhta hai, QEMU unhe dikha deta hai.

## Files

- `compositor.config`: kernel ke extra options (`DRM`, `DRM_VIRTIO_GPU`, `VIRTIO_INPUT`, `INPUT_EVDEV`, sab `=y`). `zl-base.config` nahi badalta, ye uske upar lagta hai.
- `build-ui-kernel.sh`: kernel ka apna `build-kernel.sh` hi chalata hai, `zl-base.config` + `compositor.config` ke saath, alag folder `~/zl-work/build-arm64-ui` mein.
- `build-ui-initramfs.sh`: busybox + `zl-compositor` ka chhota initramfs (`~/zl-work/initramfs-ui.cpio.gz`).
- `init`: sirf is test ka PID 1 (zl-init nahi). Compositor chala ke band.
- `run-ui-qemu.sh`: QEMU chalata hai. `ZL_SHOT=file.png` se aakhri frame ka screenshot, `ZL_VIEW=1` se QEMU ki window khulti hai.
- `results/`: test ke nateeje.

## Chalana

```sh
sudo apt install qemu-system-arm gcc-aarch64-linux-gnu flex bison bc libssl-dev libelf-dev cpio imagemagick
./build-ui-kernel.sh
./build-ui-initramfs.sh                      # busybox source busybox.net se
# ya pehle se bana static busybox:  BUSYBOX_BIN=/path/busybox ./build-ui-initramfs.sh
#   (Ubuntu: `apt-get download busybox-static:arm64`, phir dpkg-deb -x, usr/bin/busybox)
FRAMES=300 ./run-ui-qemu.sh                  # serial pe flip summary
ZL_VIEW=1 FRAMES=1000 ./run-ui-qemu.sh       # apni aankh se window dekho
```

Sahi chala to log mein `summary: 300 flips ... missed vblank 0` aur `ZL-COMP-OK` aata hai.

**Dhyan:** QEMU ka vblank nakli timer hai (virtio-gpu 75 Hz), isliye flip time ke number sirf loop sahi hai ya nahi ye dikhate hain, asli panel ka latency nahi.

Wapas: [compositor/](../README.md)
