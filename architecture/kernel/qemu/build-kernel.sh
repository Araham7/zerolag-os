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
# FRAGS: base ke upar aur fragments (space se alag), jaise test kernel ke liye config/zl-test.config.
# Test kernel ko alag OUT mein banao (OUT=$WORK/build-arm64-test), taaki phone wala kernel saaf rahe.
FRAGS="${FRAGS:-}"
JOBS="${JOBS:-$(nproc)}"
ZL_NO_FETCH="${ZL_NO_FETCH:-0}"                  # 1 = bina network, jo source hai wahi build
export ARCH=arm64 CROSS_COMPILE="${CROSS_COMPILE:-aarch64-linux-gnu-}"

mkdir -p "$WORK"
if [ ! -d "$KSRC/.git" ]; then
  echo ">> zl-kernel clone (shallow, sirf $KBRANCH)"
  git clone --depth 1 --branch "$KBRANCH" --single-branch "$KREPO" "$KSRC"
elif [ "$ZL_NO_FETCH" != 1 ]; then
  # Pehle se clone hai: naya $KBRANCH laao, lekin tumhara apna kaam kabhi mat mitao.
  # Update sirf tab, jab working tree saaf ho aur HEAD wahi ho jo pichhli baar remote pe tha
  # (yaani tumhare koi apne commits nahi). Warna jo hai wahi build hota hai, warning ke saath.
  echo ">> $KSRC: $KBRANCH ka naya version dekh rahe"
  old_remote="$(git -C "$KSRC" rev-parse -q --verify "refs/remotes/origin/$KBRANCH" || true)"
  head="$(git -C "$KSRC" rev-parse HEAD)"
  # Naya tip pehle alag ref mein; origin wala ref tabhi aage badhta hai jab source update ho,
  # taaki ek baar update chhootne ke baad agli baar bhi sahi pehchaan ho.
  git -C "$KSRC" fetch --depth 1 --refmap= origin "+refs/heads/$KBRANCH:refs/zl/fetched"
  new_remote="$(git -C "$KSRC" rev-parse refs/zl/fetched)"
  if [ "$head" = "$new_remote" ]; then
    git -C "$KSRC" update-ref "refs/remotes/origin/$KBRANCH" "$new_remote"
    echo ">> source pehle se latest hai"
  elif [ -n "$(git -C "$KSRC" status --porcelain --untracked-files=no)" ]; then
    echo "!! $KSRC mein bina commit ke badlaav hain: update nahi kiya, purana source build hoga"
  elif [ "$head" != "$old_remote" ]; then
    echo "!! $KSRC mein tumhare apne commits hain: update nahi kiya, purana source build hoga"
    echo "!! naya $KBRANCH: $new_remote (khud rebase/merge karo)"
  else
    git -C "$KSRC" checkout -q -B "$KBRANCH" "$new_remote"
    git -C "$KSRC" update-ref "refs/remotes/origin/$KBRANCH" "$new_remote"
    echo ">> source update: ${head:0:12} -> ${new_remote:0:12}"
  fi
fi
echo ">> source: $(git -C "$KSRC" log -1 --format='%h %s') (branch $(git -C "$KSRC" rev-parse --abbrev-ref HEAD))"

ALL=("$FRAG")
for f in $FRAGS; do case "$f" in /*) ALL+=("$f") ;; *) ALL+=("$HERE/../$f") ;; esac; done
echo ">> defconfig + $(for f in "${ALL[@]}"; do printf '%s ' "$(basename "$f")"; done)"
make -C "$KSRC" O="$OUT" defconfig
"$KSRC/scripts/kconfig/merge_config.sh" -O "$OUT" -m "$OUT/.config" "${ALL[@]}"
make -C "$KSRC" O="$OUT" olddefconfig

# Fragment ka har option sach mein laga ya nahi, check karo:
# "CONFIG_X=..." wahi value honi chahiye, "# CONFIG_X is not set" band hona chahiye
# (koi doosra option use select karke on kar sakta hai).
fail=0
for frag in "${ALL[@]}"; do
while IFS= read -r line; do
  case "$line" in
    CONFIG_*=*)
      grep -qx "$line" "$OUT/.config" || { echo "!! nahi laga: $line"; fail=1; } ;;
    "# CONFIG_"*" is not set")
      opt="${line#\# }"; opt="${opt%% is not set}"
      if grep -q "^$opt=" "$OUT/.config"; then
        echo "!! band nahi hua: $line (abhi: $(grep "^$opt=" "$OUT/.config"))"; fail=1
      fi ;;
  esac
done < "$frag"
done
[ "$fail" = 0 ] || { echo "!! config fragment poora nahi laga, upar dekho"; exit 1; }
echo ">> config OK (PREEMPT_RT on)"

echo ">> build Image (-j$JOBS)"
make -C "$KSRC" O="$OUT" -j"$JOBS" Image
ls -lh "$OUT/arch/arm64/boot/Image"
