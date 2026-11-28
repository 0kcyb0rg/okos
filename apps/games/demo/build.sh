#!/bin/sh
# Builds the PlayStation pad test (needs gcc-mipsel-linux-gnu): demo/build.sh -> demos/okOS Pad Test.exe
set -e
cd "$(dirname "$0")"
CF="-march=r3000 -mabi=32 -EL -msoft-float -mno-abicalls -fno-pic -G0 -O1 -ffreestanding -nostdlib -fno-builtin"
mipsel-linux-gnu-gcc $CF -c start.S -o /tmp/pt-start.o
mipsel-linux-gnu-gcc $CF -c main.c -o /tmp/pt-main.o
mipsel-linux-gnu-ld -T ld.x -o /tmp/pt.elf /tmp/pt-start.o /tmp/pt-main.o
mipsel-linux-gnu-objcopy -O binary /tmp/pt.elf /tmp/pt.bin
python3 - <<'PY'
import struct
b = open('/tmp/pt.bin', 'rb').read(); b += b'\0' * ((-len(b)) % 2048)
h = bytearray(2048); h[0:8] = b'PS-X EXE'
struct.pack_into('<IIII', h, 0x10, 0x80010000, 0, 0x80010000, len(b))
struct.pack_into('<I', h, 0x30, 0x801FFF00)
m = b'Sony Computer Entertainment Inc. for North America area'; h[0x4C:0x4C + len(m)] = m
open('../demos/okOS Pad Test.exe', 'wb').write(bytes(h) + b)
PY
echo built "demos/okOS Pad Test.exe"
