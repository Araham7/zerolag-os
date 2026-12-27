#!/usr/bin/env bash
# run-ui-qemu.sh: zl-kernel + initramfs-ui ko QEMU mein virtio-gpu screen ke saath chalao.
# ZL_SHOT=out.png ho to aakhri frame ka screenshot (QEMU monitor ka screendump) bhi leta hai.
# Laptop pe khud dekhna ho:  ZL_VIEW=1 ./run-ui-qemu.sh  (QEMU ki window khulegi)
set -euo pipefail
WORK="${WORK:-$HOME/zl-work}"
IMAGE="${IMAGE:-$WORK/build-arm64-ui/arch/arm64/boot/Image}"
INITRD="${INITRD:-$WORK/initramfs-ui.cpio.gz}"
FRAMES="${FRAMES:-300}"; HOLD="${HOLD:-0}"
ZL_SHOT="${ZL_SHOT:-}"; ZL_VIEW="${ZL_VIEW:-0}"
[ -n "$ZL_SHOT" ] && [ "$HOLD" = 0 ] && HOLD=6
MON="$WORK/qemu-ui.mon"; rm -f "$MON" "$WORK/qemu-ui.log" "$WORK/shot.ppm"

if [ "$(uname -m)" = aarch64 ] && [ -w /dev/kvm ]; then ACCEL=(-accel kvm -cpu host); else ACCEL=(-accel tcg,thread=multi -cpu max); fi
DISPLAY_OPT=(-display none); [ "$ZL_VIEW" = 1 ] && DISPLAY_OPT=(-display gtk)

if [ -n "$ZL_SHOT" ]; then
  ( # flip summary dikhne ke baad screendump
    for _ in $(seq 1 600); do grep -q "^summary:" "$WORK/qemu-ui.log" 2>/dev/null && break; sleep 0.5; done
    sleep 1
    printf 'screendump %s\n' "$WORK/shot.ppm" | python3 -c '
import socket,sys,time
s=socket.socket(socket.AF_UNIX); s.connect(sys.argv[1]); time.sleep(0.3)
s.sendall(sys.stdin.read().encode()); time.sleep(1.5)' "$MON"
    convert "$WORK/shot.ppm" "$ZL_SHOT" 2>/dev/null || cp "$WORK/shot.ppm" "$ZL_SHOT"
    echo ">> screenshot: $ZL_SHOT" ) &
fi

qemu-system-aarch64 -M virt "${ACCEL[@]}" -smp 2 -m 1024 \
  -kernel "$IMAGE" -initrd "$INITRD" \
  -append "console=ttyAMA0 zl.frames=$FRAMES zl.hold=$HOLD" \
  -device virtio-gpu-pci "${DISPLAY_OPT[@]}" \
  -serial stdio -monitor "unix:$MON,server,nowait" -no-reboot 2>&1 | tee "$WORK/qemu-ui.log"
wait
