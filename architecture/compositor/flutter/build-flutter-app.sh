#!/usr/bin/env bash
# build-flutter-app.sh: zl-flutter embedder + demo app bundle banao, aur Qt wale arm64 rootfs disk
# ($WORK/qt-root -> $WORK/qt-rootfs.ext4) mein /opt/zl/flutter pe daal do. Pehle ./fetch-flutter.sh.
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
WORK="${WORK:-$HOME/zl-work}"; ROOT="$WORK/qt-root"
export PATH="$WORK/flutter/bin:$PATH" FLUTTER_SUPPRESS_ANALYTICS=true CI=true
[ -f "$WORK/flengine/embedder/libflutter_engine.so" ] || { echo "!! pehle ./fetch-flutter.sh"; exit 1; }
[ -d "$ROOT/usr/lib/aarch64-linux-gnu" ] || { echo "!! pehle ../qt/fetch-qt-sysroot.sh (wahi arm64 rootfs)"; exit 1; }
make -C "$HERE" WORK="$WORK" >/dev/null
mkdir -p "$HERE/zl_flutter_demo/fonts"   # Flutter apne fonts bundle se leta hai (system fontconfig nahi)
cp "$ROOT"/usr/share/fonts/truetype/dejavu/DejaVuSans{,-Bold}.ttf "$HERE/zl_flutter_demo/fonts/"
( cd "$HERE/zl_flutter_demo" && flutter build bundle --debug >/dev/null )
DEST="$ROOT/opt/zl/flutter"; rm -rf "$DEST"; mkdir -p "$DEST"
install -m 755 "$HERE/zl-flutter" "$DEST/"
install -m 644 "$WORK/flengine/embedder/libflutter_engine.so" "$DEST/"
install -m 644 "$WORK/flutter/bin/cache/artifacts/engine/linux-x64/icudtl.dat" "$DEST/"   # ICU data har platform pe ek jaisa
cp -r "$HERE/zl_flutter_demo/build/flutter_assets" "$DEST/"
"$HERE/../qt/build-qt-rootfs.sh"
