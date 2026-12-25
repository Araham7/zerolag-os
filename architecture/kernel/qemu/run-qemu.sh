#!/usr/bin/env bash
# run-qemu.sh: zl-kernel ko QEMU "virt" machine pe boot karta hai.
#   ./run-qemu.sh              -> baseline test, log $WORK/qemu-boot.log mein
#   ZL_TEST=shell ./run-qemu.sh -> busybox shell (bahar nikalne ke liye: Ctrl-A phir X)
set -euo pipefail

WORK="${WORK:-$HOME/zl-work}"
IMAGE="${IMAGE:-$WORK/build-arm64/arch/arm64/boot/Image}"
INITRD="${INITRD:-$WORK/initramfs.cpio.gz}"
SMP="${SMP:-4}"; MEM="${MEM:-1024}"
ZL_TEST="${ZL_TEST:-baseline}"; ZL_DUR="${ZL_DUR:-30}"
ZL_CPUS="${ZL_CPUS:-}"            # jaise: ZL_CPUS=2,3 (khaali = sab online CPUs)
EXTRA="${EXTRA:-}"                # jaise: EXTRA="isolcpus=2,3 nohz_full=2,3 rcu_nocbs=2,3"

# arm64 host + /dev/kvm ho to asli CPU (KVM), warna TCG emulation (latency number bekaar)
if [ "$(uname -m)" = aarch64 ] && [ -w /dev/kvm ]; then
  ACCEL=(-accel kvm -cpu host); MODE=kvm
else
  ACCEL=(-accel tcg,thread=multi -cpu max); MODE=tcg
fi
echo ">> QEMU mode: $MODE"

APPEND="console=ttyAMA0 zl.test=$ZL_TEST zl.dur=$ZL_DUR${ZL_CPUS:+ zl.cpus=$ZL_CPUS} $EXTRA"
qemu-system-aarch64 -M virt "${ACCEL[@]}" -smp "$SMP" -m "$MEM" \
  -kernel "$IMAGE" -initrd "$INITRD" -append "$APPEND" \
  -nographic -no-reboot 2>&1 | tee "$WORK/qemu-boot.log"
