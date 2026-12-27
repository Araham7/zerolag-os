#!/usr/bin/env bash
# fetch-lvgl.sh: LVGL ka source unke GitHub se laata hai (repo mein copy nahi hota, credit unka).
# LVGL: https://lvgl.io, MIT license, (c) LVGL Kft. Output: $WORK/src/lvgl-$LVGL_VER
set -euo pipefail
WORK="${WORK:-$HOME/zl-work}"
LVGL_VER="${LVGL_VER:-9.6.1}"
DST="$WORK/src/lvgl-$LVGL_VER"
mkdir -p "$WORK/src"
if [ -f "$DST/lvgl.h" ]; then echo ">> LVGL $LVGL_VER pehle se hai: $DST"; exit 0; fi
git clone --depth 1 --branch "v$LVGL_VER" https://github.com/lvgl/lvgl "$DST"
echo ">> LVGL $LVGL_VER: $DST"
