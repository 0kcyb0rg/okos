#!/bin/sh
# Builds okos-term (the okOS terminal): src/build_linux.sh [ffmpeg_prefix]
# Needs libvterm-dev (linked statically, so the laptop doesn't need it).
set -e
cd "$(dirname "$0")/.."
FF=${1:-${FFMPEG_PREFIX:-/opt/ffnet}}
mkdir -p build
CF="-O2 -march=x86-64 -mtune=core2 -pthread -DATV_LINUX -DHOST -Wall -Wno-unused-function -Wno-format-truncation -Wno-unused-result -Wno-misleading-indentation"
INC="-Isrc -I../../libatv -I$FF/include $(pkg-config --cflags libdrm)"
gcc $CF $INC -c src/term.c -o build/term.o
gcc $CF $INC -c ../../libatv/ui.c -o build/ui.o
gcc $CF $INC -c ../../libatv/plat_linux.c -o build/plat_linux.o
gcc -pthread -o build/okos-term build/term.o build/ui.o build/plat_linux.o /usr/lib/x86_64-linux-gnu/libvterm.a -ldrm -lasound -lm -lutil
strip build/okos-term
echo built build/okos-term
