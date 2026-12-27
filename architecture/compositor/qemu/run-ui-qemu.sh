#!/usr/bin/env bash
# run-ui-qemu.sh: zl-kernel + initramfs-ui ko QEMU mein virtio-gpu screen ke saath chalao.
# ZL_SHOT=out.png ho to aakhri frame ka screenshot (QEMU monitor ka screendump) bhi leta hai.
# ZL_INPUT=touch (default) | tablet | mouse | none: QEMU mein kaunsa input device lagana.
# ZL_MARGIN_US=5000: frame scheduler vblank se kitna pehle jaage (0 = band). ZL_RT_PRIO=80 ZL_CPU=1: SCHED_FIFO + CPU pin.
# ZL_APP=demo | ui | lvgl: compositor --server ke saath; demo = zl-display-demo (drawing), ui = zl-ui-demo (Settings), lvgl = zl-lvgl (LVGL Settings).
# ZL_INPUT_TEST=1: send-input.py se nakli touch/mouse bhejo aur latency naapo.
# Laptop pe khud dekhna ho:  ZL_VIEW=1 ./run-ui-qemu.sh  (QEMU ki window khulegi, mouse se chalao)
set -euo pipefail
WORK="${WORK:-$HOME/zl-work}"
IMAGE="${IMAGE:-$WORK/build-arm64-ui/arch/arm64/boot/Image}"
INITRD="${INITRD:-$WORK/initramfs-ui.cpio.gz}"
HERE="$(cd "$(dirname "$0")" && pwd)"
ZL_FRAMES="${ZL_FRAMES:-300}"; ZL_HOLD="${ZL_HOLD:-0}"
ZL_SHOT="${ZL_SHOT:-}"; ZL_VIEW="${ZL_VIEW:-0}"
ZL_MARGIN_US="${ZL_MARGIN_US:-5000}"; ZL_RT_PRIO="${ZL_RT_PRIO:-0}"; ZL_CPU="${ZL_CPU:--1}"
ZL_APP="${ZL_APP:-}"; ZL_INPUT="${ZL_INPUT:-touch}"; ZL_INPUT_TEST="${ZL_INPUT_TEST:-0}"
[ -n "$ZL_SHOT" ] && [ "$ZL_HOLD" = 0 ] && ZL_HOLD=6
MON="$WORK/qemu-ui.mon"; QMP="$WORK/qemu-ui.qmp"
rm -f "$MON" "$QMP" "$WORK/qemu-ui.log" "$WORK/shot.ppm"
case "$ZL_INPUT" in
  touch)  INPUT_DEV=(-device virtio-multitouch-pci) ;;
  tablet) INPUT_DEV=(-device virtio-tablet-pci) ;;
  mouse)  INPUT_DEV=(-device virtio-mouse-pci) ;;
  none)   INPUT_DEV=() ;;
  *) echo "!! ZL_INPUT=$ZL_INPUT samajh nahi aaya (touch|tablet|mouse|none)"; exit 1 ;;
esac
if [ "$ZL_INPUT_TEST" = 1 ]; then
  [ "$ZL_INPUT" = touch ] || [ "$ZL_INPUT" = tablet ] || { echo "!! ZL_INPUT_TEST ke liye ZL_INPUT=touch ya tablet"; exit 1; }
  KIND="$ZL_INPUT"; WAIT_TEXT="zl-input:"
  [ "$ZL_APP" = demo ] && WAIT_TEXT="zl-display-demo: pehla frame"   # app ki window aane tak ruko
  [ "$ZL_APP" = ui ] && { KIND=ui; WAIT_TEXT="zl-ui: pehla frame"; }
  [ "$ZL_APP" = lvgl ] && { KIND=ui; WAIT_TEXT="zl-lvgl: pehla frame"; }
  python3 "$HERE/send-input.py" "$QMP" "$WORK/qemu-ui.log" "$KIND" "$WAIT_TEXT" &
fi

if [ "$(uname -m)" = aarch64 ] && [ -w /dev/kvm ]; then ACCEL=(-accel kvm -cpu host); else ACCEL=(-accel tcg,thread=multi -cpu max); fi
DISPLAY_OPT=(-display none); [ "$ZL_VIEW" = 1 ] && DISPLAY_OPT=(-display gtk)

if [ -n "$ZL_SHOT" ]; then
  ( # flip summary dikhne ke baad screendump
    for _ in $(seq 1 600); do grep -q "^ZL-COMP-OK" "$WORK/qemu-ui.log" 2>/dev/null && break; sleep 0.5; done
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
  -append "console=ttyAMA0 zl.frames=$ZL_FRAMES zl.hold=$ZL_HOLD zl.margin_us=$ZL_MARGIN_US zl.rt_prio=$ZL_RT_PRIO zl.cpu=$ZL_CPU${ZL_APP:+ zl.app=$ZL_APP}" \
  -device virtio-gpu-pci "${INPUT_DEV[@]}" "${DISPLAY_OPT[@]}" \
  -serial stdio -monitor "unix:$MON,server,nowait" -qmp "unix:$QMP,server,nowait" -no-reboot 2>&1 | tee "$WORK/qemu-ui.log"
wait
