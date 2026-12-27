#!/usr/bin/env bash
# build-ui-initramfs.sh: chhota busybox initramfs jisme zl-compositor hai.
# Output: $WORK/initramfs-ui.cpio.gz
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
WORK="${WORK:-$HOME/zl-work}"
SRC="$WORK/src"; BLD="$WORK/bld-ui"; ROOT="$BLD/rootfs"
CC_PREFIX="${CROSS_COMPILE:-aarch64-linux-gnu-}"
JOBS="${JOBS:-$(nproc)}"
BB_VER=1.36.1
BUSYBOX_TAR="${BUSYBOX_TAR:-$SRC/busybox-$BB_VER.tar.bz2}"
# BUSYBOX_BIN: pehle se bana static arm64 busybox (jaise Ubuntu ka busybox-static:arm64 .deb se).
# Khaali ho to busybox source se build hota hai.
BUSYBOX_BIN="${BUSYBOX_BIN:-}"

mkdir -p "$SRC" "$BLD"
cd "$BLD"
if [ -z "$BUSYBOX_BIN" ] && [ ! -x "busybox-$BB_VER/busybox" ]; then
  [ -f "$BUSYBOX_TAR" ] || curl -fL -o "$BUSYBOX_TAR" "https://busybox.net/downloads/busybox-$BB_VER.tar.bz2"
  rm -rf "busybox-$BB_VER"; tar xf "$BUSYBOX_TAR"
  ( cd "busybox-$BB_VER"
    make ARCH=arm64 CROSS_COMPILE="$CC_PREFIX" defconfig >/dev/null
    sed -i 's/^# CONFIG_STATIC is not set/CONFIG_STATIC=y/; s/^CONFIG_TC=y/# CONFIG_TC is not set/' .config
    make ARCH=arm64 CROSS_COMPILE="$CC_PREFIX" oldconfig </dev/null >/dev/null
    make ARCH=arm64 CROSS_COMPILE="$CC_PREFIX" -j"$JOBS" >/dev/null )
fi

rm -rf "$ROOT"
if [ -n "$BUSYBOX_BIN" ]; then
  mkdir -p "$ROOT/bin"; install -m 755 "$BUSYBOX_BIN" "$ROOT/bin/busybox"
  for a in sh mount sed ls echo uname poweroff sleep cat test [ mkdir; do ln -s busybox "$ROOT/bin/$a"; done
else
  make -C "busybox-$BB_VER" ARCH=arm64 CROSS_COMPILE="$CC_PREFIX" CONFIG_PREFIX="$ROOT" install >/dev/null
fi
mkdir -p "$ROOT"/{proc,sys,dev,tmp,usr/bin}
make -C "$HERE/../src" CROSS_COMPILE="$CC_PREFIX" >/dev/null
make -C "$HERE/../protocol" CROSS_COMPILE="$CC_PREFIX" >/dev/null
make -C "$HERE/../ui" CROSS_COMPILE="$CC_PREFIX" >/dev/null
cp "$HERE/../src/zl-compositor" "$HERE/../protocol/zl-display-demo" "$HERE/../ui/zl-ui-demo" "$ROOT/usr/bin/"
"${CC_PREFIX}strip" "$ROOT/usr/bin/zl-compositor" "$ROOT/usr/bin/zl-display-demo" "$ROOT/usr/bin/zl-ui-demo"
# LVGL app sirf tab, jab LVGL ka source pehle se laaya gaya ho (../lvgl/fetch-lvgl.sh)
if [ -f "$WORK/src/lvgl-${LVGL_VER:-9.6.1}/lvgl.h" ]; then
  make -C "$HERE/../lvgl" CROSS_COMPILE="$CC_PREFIX" WORK="$WORK" -j"$JOBS" >/dev/null
  cp "$HERE/../lvgl/zl-lvgl" "$ROOT/usr/bin/"; "${CC_PREFIX}strip" "$ROOT/usr/bin/zl-lvgl"
else
  echo ">> LVGL source nahi mila, zl-lvgl chhod diya (../lvgl/fetch-lvgl.sh chalao)"
fi
# Boot splash: repo ka logo (assets/logo) 320x320, kaale background pe, P6 PPM mein
mkdir -p "$ROOT/usr/share/zl"
convert "$HERE/../../../assets/logo/zerolag-os-logo-512.png" -resize 320x320 -background black -flatten \
  -depth 8 "ppm:$ROOT/usr/share/zl/splash.ppm"
install -m 755 "$HERE/init" "$ROOT/init"
( cd "$ROOT" && find . | cpio -o -H newc --quiet | gzip -9 > "$WORK/initramfs-ui.cpio.gz" )
ls -lh "$WORK/initramfs-ui.cpio.gz"
