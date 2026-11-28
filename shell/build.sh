#!/bin/sh
# Builds okos-home: shell/build.sh [ffmpeg_prefix]  (FFmpeg headers only; nothing from it is linked)
set -e
cd "$(dirname "$0")"
FF=${1:-${FFMPEG_PREFIX:-/opt/ffmin}}
mkdir -p build
CF="-O2 -march=x86-64 -mtune=core2 -pthread -DATV_LINUX -DHOST -Wall -Wno-unused-function -Wno-format-truncation -Wno-unused-result -Wno-discarded-qualifiers -Wno-incompatible-pointer-types"
INC="-I../libatv -I$FF/include $(pkg-config --cflags libdrm)"
gcc $CF $INC -c home.c -o build/home.o
gcc $CF $INC -c ../libatv/ui.c -o build/ui.o
gcc $CF $INC -c ../libatv/plat_linux.c -o build/plat_linux.o
gcc -pthread -o build/okos-home build/home.o build/ui.o build/plat_linux.o -ldrm -lasound -lm
strip build/okos-home
echo built build/okos-home
