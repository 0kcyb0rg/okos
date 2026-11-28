#!/bin/sh
# Builds the emulator cores the Games app loads, for a Core 2 (no AVX, no SSE4.1):
#   tools/build_cores.sh [work_dir]   -> apps/games/build/cores/*_libretro.so
set -e
HERE=$(cd "$(dirname "$0")/.." && pwd)
WORK=${1:-${WORK:-/var/tmp/okos-build}}/cores-src
OUT=$HERE/apps/games/build/cores
mkdir -p "$WORK" "$OUT"
# name  git url  commit
CORES="pcsx_rearmed https://github.com/libretro/pcsx_rearmed.git 8625c395a24411f8c77e69802b516df9c613a712"
echo "$CORES" | while read -r name url commit; do
    [ -n "$name" ] || continue
    if [ -f "$OUT/${name}_libretro.so" ] && [ "$(cat "$OUT/${name}.commit" 2>/dev/null)" = "$commit" ]; then continue; fi
    S=$WORK/$name
    [ -d "$S/.git" ] || git clone -q "$url" "$S"
    cd "$S"
    git fetch -q origin "$commit" 2>/dev/null || git fetch -q origin
    git checkout -q "$commit"
    git submodule update -q --init
    make -f Makefile.libretro clean >/dev/null 2>&1 || true
    CFLAGS="-march=core2 -mtune=generic" make -f Makefile.libretro platform=unix -j"$(nproc)" >/dev/null
    install -m 755 "${name}_libretro.so" "$OUT/"
    strip "$OUT/${name}_libretro.so"
    echo "$commit" > "$OUT/${name}.commit"
    echo "built $name ($commit)"
done
