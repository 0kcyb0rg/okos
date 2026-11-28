#!/bin/sh
# Builds Files: src/build_linux.sh [ffmpeg_prefix]  (FFmpeg headers only; pictures are read with stb_image)
set -e
cd "$(dirname "$0")/.."
FF=${1:-${FFMPEG_PREFIX:-/opt/ffnet}}
mkdir -p build
CF="-O2 -march=x86-64 -mtune=core2 -pthread -DATV_LINUX -DHOST -Wall -Wno-unused-function -Wno-format-truncation -Wno-unused-result -Wno-misleading-indentation"
INC="-Isrc -I../../libatv -I$FF/include $(pkg-config --cflags libdrm)"
gcc $CF $INC -c src/files.c -o build/files.o
gcc $CF $INC -c ../../libatv/ui.c -o build/ui.o
gcc $CF $INC -c ../../libatv/plat_linux.c -o build/plat_linux.o
gcc -pthread -o build/files build/files.o build/ui.o build/plat_linux.o -ldrm -lasound -lm
strip build/files
echo built build/files
