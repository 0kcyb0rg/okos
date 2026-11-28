#!/bin/sh
# Builds Radio for okOS: src/build_linux.sh [ffmpeg_prefix]  (FFmpeg with network + gnutls, see build_iso.sh)
set -e
cd "$(dirname "$0")/.."
FF=${1:-${FFMPEG_PREFIX:-/opt/ffnet}}
mkdir -p build
CF="-O2 -march=x86-64 -mtune=core2 -pthread -DATV_LINUX -DHOST -Wall -Wno-unused-function -Wno-format-truncation -Wno-unused-result -Wno-deprecated-declarations"
INC="-Isrc -I../../libatv -I$FF/include $(pkg-config --cflags libdrm)"
gcc $CF $INC -c src/radio.c -o build/radio.o
gcc $CF $INC -c ../../libatv/ui.c -o build/ui.o
gcc $CF $INC -c ../../libatv/plat_linux.c -o build/plat_linux.o
gcc -pthread -o build/radio build/radio.o build/ui.o build/plat_linux.o \
  $FF/lib/libavformat.a $FF/lib/libavcodec.a $FF/lib/libswresample.a $FF/lib/libavutil.a \
  -lgnutls -ldrm -lasound -lz -lm
strip build/radio
echo built build/radio
