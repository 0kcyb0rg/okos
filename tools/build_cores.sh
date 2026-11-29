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

# PPSSPP (PSP): cmake build, software rendering only, plus the asset subset it needs.
PPSSPP_COMMIT=b00192d54b76f5a984e58c927fa243a8ab8af5d7
if [ ! -f "$OUT/ppsspp_libretro.so" ] || [ "$(cat "$OUT/ppsspp.commit" 2>/dev/null)" != "$PPSSPP_COMMIT" ]; then
    S=$WORK/ppsspp
    [ -d "$S/.git" ] || git clone -q https://github.com/hrydgard/ppsspp.git "$S"
    cd "$S"
    git fetch -q origin "$PPSSPP_COMMIT" 2>/dev/null || git fetch -q origin
    git checkout -q "$PPSSPP_COMMIT"
    git submodule update -q --init --recursive
    mkdir -p build-lr && cd build-lr
    cmake .. -DLIBRETRO=ON -DCMAKE_BUILD_TYPE=Release -DUSE_DISCORD=OFF -DUSE_MINIUPNPC=OFF \
        -DCMAKE_C_FLAGS="-march=core2 -mtune=generic" -DCMAKE_CXX_FLAGS="-march=core2 -mtune=generic" >/dev/null
    make -j"$(nproc)" ppsspp_libretro >/dev/null
    install -m 755 lib/ppsspp_libretro.so "$OUT/"
    strip "$OUT/ppsspp_libretro.so"
    A=$OUT/PPSSPP; rm -rf "$A"; mkdir -p "$A/lang"
    cp -r ../assets/flash0 "$A/"
    for f in compat.ini knownfuncs.ini langregion.ini redump.csv ppge_atlas.zim ppge_atlas.meta \
             font_atlas.zim font_atlas.meta asciifont_atlas.zim asciifont_atlas.meta; do
        [ -e "../assets/$f" ] && cp "../assets/$f" "$A/"
    done
    cp ../assets/lang/en_US.ini "$A/lang/"
    echo "$PPSSPP_COMMIT" > "$OUT/ppsspp.commit"
    echo "built ppsspp ($PPSSPP_COMMIT)"
fi
