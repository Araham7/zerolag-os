#!/usr/bin/env bash
# build-kernel.sh: zl-kernel (zl/7.3.y) ko arm64 ke liye PREEMPT_RT ke saath build karta hai.
# Output: $OUT/arch/arm64/boot/Image
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
WORK="${WORK:-$HOME/zl-work}"
KSRC="${KSRC:-$WORK/zl-kernel}"                 # kernel source
OUT="${OUT:-$WORK/build-arm64}"                  # build folder (source ke bahar)
KREPO="${KREPO:-https://github.com/Araham7/zl-kernel.git}"
KBRANCH="${KBRANCH:-zl/7.3.y}"
FRAG="${FRAG:-$HERE/../config/zl-base.config}"
JOBS="${JOBS:-$(nproc)}"
export ARCH=arm64 CROSS_COMPILE="${CROSS_COMPILE:-aarch64-linux-gnu-}"

mkdir -p "$WORK"
if [ ! -d "$KSRC/.git" ]; then
  echo ">> zl-kernel clone (shallow, sirf $KBRANCH)"
  git clone --depth 1 --branch "$KBRANCH" --single-branch "$KREPO" "$KSRC"
fi

echo ">> defconfig + $(basename "$FRAG")"
make -C "$KSRC" O="$OUT" defconfig
"$KSRC/scripts/kconfig/merge_config.sh" -O "$OUT" -m "$OUT/.config" "$FRAG"
make -C "$KSRC" O="$OUT" olddefconfig

# Fragment ka har option sach mein laga ya nahi, check karo
fail=0
while IFS= read -r line; do
  case "$line" in CONFIG_*=*) ;; *) continue ;; esac
  grep -qx "$line" "$OUT/.config" || { echo "!! nahi laga: $line"; fail=1; }
done < "$FRAG"
[ "$fail" = 0 ] || { echo "!! config fragment poora nahi laga, upar dekho"; exit 1; }
echo ">> config OK (PREEMPT_RT on)"

echo ">> build Image (-j$JOBS)"
make -C "$KSRC" O="$OUT" -j"$JOBS" Image
ls -lh "$OUT/arch/arm64/boot/Image"
