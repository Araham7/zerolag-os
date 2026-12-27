#!/usr/bin/env bash
# fetch-flutter.sh: Flutter SDK (stable) aur uske engine ka linux-arm64 embedder archive
# (libflutter_engine.so + flutter_embedder.h) build ke waqt laata hai. Kuch bhi repo mein copy nahi hota.
# Flutter: BSD 3-clause license, (c) The Flutter Authors / Google. Credit docs mein.
set -euo pipefail
WORK="${WORK:-$HOME/zl-work}"; VER="${FLUTTER_VERSION:-3.50.4}"
mkdir -p "$WORK/flutter-dl"; cd "$WORK"
if [ ! -x flutter/bin/flutter ]; then
  T="flutter_linux_${VER}-stable.tar.xz"
  curl -fL -o "flutter-dl/$T" "https://storage.googleapis.com/flutter_infra_release/releases/stable/linux/$T"
  tar -xf "flutter-dl/$T"
fi
git config --global --add safe.directory "$WORK/flutter" || true
ENGINE="$(cat flutter/bin/internal/engine.version)"
if [ ! -f flengine/embedder/libflutter_engine.so ]; then
  curl -fL -o flutter-dl/linux-arm64-embedder.zip \
    "https://storage.googleapis.com/flutter_infra_release/flutter/$ENGINE/linux-arm64/linux-arm64-embedder.zip"
  mkdir -p flengine/embedder && (cd flengine/embedder && unzip -oq ../../flutter-dl/linux-arm64-embedder.zip)
fi
FLUTTER_SUPPRESS_ANALYTICS=true flutter/bin/flutter --disable-analytics >/dev/null 2>&1 || true
flutter/bin/flutter precache --universal >/dev/null
echo "Flutter $VER, engine $ENGINE taiyaar: $WORK/flutter, $WORK/flengine/embedder"
