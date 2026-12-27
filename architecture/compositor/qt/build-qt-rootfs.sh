#!/usr/bin/env bash
# build-qt-rootfs.sh: Qt sysroot + qzldisplay plugin + zl-qt-demo ko ek ext4 disk image mein.
# QEMU mein ise /dev/vda pe lagaya jaata hai (run-ui-qemu.sh ZL_APP=qt), init ise /qt pe mount karta hai.
# Output: $WORK/qt-rootfs.ext4
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
WORK="${WORK:-$HOME/zl-work}"; ROOT="$WORK/qt-root"
[ -d "$ROOT/usr/include/aarch64-linux-gnu/qt6" ] || { echo "!! pehle ./fetch-qt-sysroot.sh"; exit 1; }
make -C "$HERE" WORK="$WORK" >/dev/null
mkdir -p "$ROOT/opt/zl/bin" "$ROOT/opt/zl/plugins/platforms"
install -m 755 "$HERE/zl-qt-demo" "$ROOT/opt/zl/bin/"
install -m 644 "$HERE/libqzldisplay.so" "$ROOT/opt/zl/plugins/platforms/"
rm -f "$WORK/qt-rootfs.ext4"
mke2fs -q -t ext4 -d "$ROOT" "$WORK/qt-rootfs.ext4" 1200M
ls -lh "$WORK/qt-rootfs.ext4"
