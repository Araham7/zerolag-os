#!/usr/bin/env bash
# fetch-qt-sysroot.sh: Ubuntu 24.04 (noble) ke arm64 Qt 6 packages (aur unki saari dependencies)
# download karke ek sysroot folder mein nikalta hai. Isi se plugin build hota hai aur QEMU ka
# Qt rootfs bhi banta hai. Qt (The Qt Company, LGPL-3.0/GPL) repo mein copy nahi hota.
# Output: $WORK/qt-root
set -euo pipefail
WORK="${WORK:-$HOME/zl-work}"
DEBS="$WORK/qtdebs"; ROOT="$WORK/qt-root"
if [ ! -f /etc/apt/sources.list.d/arm64-ports.list ]; then
  sudo dpkg --add-architecture arm64
  echo "deb [arch=arm64] http://ports.ubuntu.com/ubuntu-ports noble main universe" | sudo tee /etc/apt/sources.list.d/arm64-ports.list >/dev/null
  sudo apt-get update -qq || true
fi
mkdir -p "$DEBS/partial"; : > "$WORK/empty-status"
# Khaali dpkg status: apt sochta hai kuch install nahi, to poori dependency list arm64 ki laata hai.
apt-get -qq -o APT::Architecture=arm64 -o APT::Architectures::=arm64 -o Dir::State::status="$WORK/empty-status" \
  -o Dir::Cache::archives="$DEBS" -o Debug::NoLocking=1 --download-only -y --no-install-recommends \
  install qt6-base-dev qt6-base-private-dev libc6-dev libstdc++-13-dev fonts-dejavu-core
rm -rf "$ROOT"; mkdir -p "$ROOT"
for d in "$DEBS"/*.deb; do dpkg-deb -x "$d" "$ROOT"; done
# usrmerge wale links (Ubuntu ka base-files deta hai, jo humne nahi liya)
mkdir -p "$ROOT/lib"
ln -sfn ../usr/lib/aarch64-linux-gnu "$ROOT/lib/aarch64-linux-gnu"
ln -sfn ../usr/lib/aarch64-linux-gnu/ld-linux-aarch64.so.1 "$ROOT/lib/ld-linux-aarch64.so.1"
echo ">> Qt sysroot: $ROOT ($(ls "$DEBS"/*.deb | wc -l) packages)"
