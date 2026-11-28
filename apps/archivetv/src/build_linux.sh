#!/bin/sh
# Builds ArchiveTV for the ATV OS (x86-64 Linux): src/build_linux.sh [ffmpeg_prefix]
# Needs: gcc, libdrm-dev, libasound2-dev, zlib1g-dev, and a static FFmpeg 6 (see ../../build/ffmpeg.sh).
set -e
cd "$(dirname "$0")/.."
FF=${1:-${FFMPEG_PREFIX:-/opt/ffmin}}
mkdir -p build
CF="-O2 -march=x86-64 -mtune=core2 -pthread -DATV_LINUX -DHOST -Wall -Wno-unused-function -Wno-incompatible-pointer-types -Wno-deprecated-declarations -Wno-discarded-qualifiers -Wno-pointer-sign -Wno-format-truncation -Wno-unused-result -Wno-stringop-truncation"
INC="-Isrc -I../../libatv -I$FF/include $(pkg-config --cflags libdrm)"
gcc $CF $INC -c src/atv.c -o build/atv.o
gcc $CF $INC -c ../../libatv/ui.c -o build/ui.o
gcc $CF $INC -c ../../libatv/plat_linux.c -o build/plat_linux.o
gcc $CF $INC -c ../../libatv/ffcompat.c -o build/ffcompat.o
gcc -pthread -o build/archivetv build/atv.o build/ui.o build/plat_linux.o build/ffcompat.o \
  $FF/lib/libavformat.a $FF/lib/libavcodec.a $FF/lib/libswresample.a $FF/lib/libavutil.a \
  $(grep -q gnutls $FF/lib/pkgconfig/libavformat.pc 2>/dev/null && echo -lgnutls) -ldrm -lasound -lz -lm
strip build/archivetv
echo built build/archivetv
