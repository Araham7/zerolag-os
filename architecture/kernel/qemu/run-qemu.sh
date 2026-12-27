#!/usr/bin/env bash
# run-qemu.sh: zl-kernel ko QEMU "virt" machine pe boot karta hai.
#   ./run-qemu.sh              -> baseline test, log $WORK/qemu-boot.log mein
#   ZL_TEST=shell ./run-qemu.sh -> busybox shell (bahar nikalne ke liye: Ctrl-A phir X)
set -euo pipefail

WORK="${WORK:-$HOME/zl-work}"
IMAGE="${IMAGE:-$WORK/build-arm64/arch/arm64/boot/Image}"
INITRD="${INITRD:-$WORK/initramfs.cpio.gz}"
SMP="${SMP:-4}"; MEM="${MEM:-1024}"
ZL_NET="${ZL_NET:-0}"                   # 1 = virtio-net NIC, QEMU ka user network (DHCP 10.0.2.2, DNS 10.0.2.3)
ZL_TEST="${ZL_TEST:-baseline}"; ZL_DUR="${ZL_DUR:-30}"
ZL_CPUS="${ZL_CPUS:-}"            # jaise: ZL_CPUS=2,3 (khaali = sab online CPUs)
EXTRA="${EXTRA:-}"                # jaise: EXTRA="isolcpus=2,3 nohz_full=2,3 rcu_nocbs=2,3"
ZL_ISOL="${ZL_ISOL:-}"            # jaise: ZL_ISOL=2-3 -> ye CPUs RT ke liye alag (neeche dekho)
ZL_ISOL_DOMAIN="${ZL_ISOL_DOMAIN:-1}"  # 0 = isolcpus se "domain" hatao (cpuset partition khud karega)
ZL_INIT="${ZL_INIT:-0}"          # 1 = PID 1 shell /init nahi, apna zl-init (C); /init uska main program
ZL_PART="${ZL_PART:-}"            # ZL_TEST=part ke liye: root (default) ya isolated

# ZL_ISOL: RT cores alag karne ki poori boot line khud banao.
#   isolcpus=managed_irq,domain : scheduler load-balance aur managed IRQs in CPUs se door
#                                 (ZL_ISOL_DOMAIN=0 pe sirf managed_irq: tab domain wala kaam
#                                  boot ke baad cpuset partition karta hai, ZL_TEST=part dekho)
#   nohz_full                   : ek hi task ho to scheduler tick band
#   rcu_nocbs                   : RCU callbacks housekeeping CPUs pe
#   irqaffinity                 : baaki IRQs default se housekeeping CPUs pe
# Housekeeping = 0..SMP-1 mein se ZL_ISOL ke alawa. Test CPUs default = ZL_ISOL.
if [ -n "$ZL_ISOL" ]; then
  expand() { tr ',' '\n' <<<"$1" | while IFS=- read -r a b; do seq "$a" "${b:-$a}"; done; }
  HK=$(comm -23 <(seq 0 $((SMP-1)) | sort) <(expand "$ZL_ISOL" | sort) | sort -n | paste -sd,)
  [ -n "$HK" ] || { echo "!! ZL_ISOL=$ZL_ISOL ke baad koi housekeeping CPU nahi bacha"; exit 1; }
  ISOL_FLAGS=managed_irq,domain
  [ "$ZL_ISOL_DOMAIN" = 1 ] || ISOL_FLAGS=managed_irq
  EXTRA="isolcpus=$ISOL_FLAGS,$ZL_ISOL nohz_full=$ZL_ISOL rcu_nocbs=$ZL_ISOL irqaffinity=$HK $EXTRA"
  ZL_CPUS="${ZL_CPUS:-$ZL_ISOL}"
  echo ">> RT cores: $ZL_ISOL, housekeeping: $HK"
fi

# arm64 host + /dev/kvm ho to asli CPU (KVM), warna TCG emulation (latency number bekaar)
if [ "$(uname -m)" = aarch64 ] && [ -w /dev/kvm ]; then
  ACCEL=(-accel kvm -cpu host); MODE=kvm
else
  ACCEL=(-accel tcg,thread=multi -cpu max); MODE=tcg
fi
echo ">> QEMU mode: $MODE"

if [ "$ZL_INIT" = 1 ]; then
  # zl-init boot pe RT setup khud karta hai (zl.rt / zl.hk), phir /init test script chalata hai
  EXTRA="rdinit=/sbin/zl-init zl.run=/init${ZL_ISOL:+ zl.rt=$ZL_ISOL zl.hk=$HK} $EXTRA"
fi
APPEND="console=ttyAMA0 zl.test=$ZL_TEST zl.dur=$ZL_DUR${ZL_CPUS:+ zl.cpus=$ZL_CPUS}${ZL_PART:+ zl.part=$ZL_PART} $EXTRA"
qemu-system-aarch64 -M virt "${ACCEL[@]}" -smp "$SMP" -m "$MEM" \
  -kernel "$IMAGE" -initrd "$INITRD" -append "$APPEND" \
  $( [ "$ZL_NET" = 1 ] && echo "-nic user,model=virtio-net-pci" || echo "-nic none" ) \
  -nographic -no-reboot 2>&1 | tee "$WORK/qemu-boot.log"
