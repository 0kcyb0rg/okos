#!/bin/sh
# Builds Notes: src/build_linux.sh [ffmpeg_prefix] 
set -e
cd "$(dirname "$0")/.."
FF=${1:-${FFMPEG_PREFIX:-/opt/ffnet}}
mkdir -p build
CF="-O2 -march=x86-64 -mtune=core2 -pthread -DATV_LINUX -DHOST -Wall -Wno-unused-function -Wno-format-truncation -Wno-unused-result -Wno-misleading-indentation"
INC="-Isrc -I../../libatv -I$FF/include $(pkg-config --cflags libdrm)"
gcc $CF $INC -c src/notes.c -o build/notes.o
gcc $CF $INC -c ../../libatv/ui.c -o build/ui.o
gcc $CF $INC -c ../../libatv/plat_linux.c -o build/plat_linux.o
gcc -pthread -o build/notes build/notes.o build/ui.o build/plat_linux.o -ldrm -lasound -lm
strip build/notes
echo built build/notes
