#!/usr/bin/env python3
"""Makes overlays/scanv_<W>x<H>.ovl for a new screen size from the 640x480 one:
the rounded bezel is scaled, the scanlines are redrawn 1:1 (every 3rd row at half brightness)."""
import sys
src, W, H, out = sys.argv[1], int(sys.argv[2]), int(sys.argv[3]), sys.argv[4]
d = open(src, 'rb').read()
SW, SH = 640, 480
o = bytearray(W * H * 4)
for y in range(H):
    sy = min(SH - 1, y * SH // H)
    for x in range(W):
        sx = min(SW - 1, x * SW // W)
        i = (sy * SW + sx) * 4
        k, r, g, b = d[i], d[i + 1], d[i + 2], d[i + 3]
        j = (y * W + x) * 4
        if r == 0 and g == 0 and b == 0 and k in (128, 255):   # plain screen: our own scanlines
            o[j] = 128 if y % 3 == 0 else 255
        else:
            o[j:j + 4] = bytes((k, r, g, b))
open(out, 'wb').write(o)
