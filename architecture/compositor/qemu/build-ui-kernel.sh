#!/usr/bin/env bash
# build-ui-kernel.sh: wahi zl-kernel, lekin zl-base.config + compositor.config ke saath
# (virtio-gpu screen + virtio input). Kernel ka asli script hi chalata hai, bas FRAG aur OUT alag.
# Output: $WORK/build-arm64-ui/arch/arm64/boot/Image
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
WORK="${WORK:-$HOME/zl-work}"
mkdir -p "$WORK"
FRAG_UI="$WORK/zl-ui.config"
cat "$HERE/../../kernel/config/zl-base.config" "$HERE/compositor.config" > "$FRAG_UI"
WORK="$WORK" FRAG="$FRAG_UI" OUT="${OUT:-$WORK/build-arm64-ui}" \
  "$HERE/../../kernel/qemu/build-kernel.sh"
