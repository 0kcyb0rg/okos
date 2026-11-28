#!/usr/bin/env python3
"""One palette, everywhere.
Reads the THEMES[] table in libatv/ui.c (the single source of truth) and writes:
  out/themes.json             - every theme's colours by name, for anything else that wants them
  out/console/<name>.vtrgb    - Linux console palettes (setvtrgb) so the text console matches
  out/m5x7-2x.psf             - m5x7 as a console font, 2x (16x26 cells)
  out/m5x7-4x.bdf             - m5x7 at 4x as BDF, for grub-mkfont (the boot menu)
usage: themes.py <libatv dir> <out dir>"""
import json, os, re, sys

libdir, out = sys.argv[1], sys.argv[2]
os.makedirs(os.path.join(out, 'console'), exist_ok=True)
src = open(os.path.join(libdir, 'ui.c')).read()

FIELDS = ['outline', 'text', 'ink', 'dim', 'win', 'panel', 'rim', 'rowalt', 'hilite', 'hiedge', 'hitext',
          'accent', 'accentd', 'accentl', 'yellow', 'toast', 'sky', 'skyl', 'teal', 'lav', 'mint', 'shadow', 'bg1', 'bg2',
          'good', 'warn', 'track', 'scrtv', 'pilltext']
OPT = ['anim', 'limb', 'feet', 'more', 'tab']

body = src[src.index('static const Theme THEMES[] = {'):]
body = body[:body.index('\n};')]
themes = []
for m in re.finditer(r'\{\s*"([^"]+)",(.*?)\}\s*,\s*(?=\{\s*"|$)', body + '\n', re.S):
    name, rest = m.group(1), m.group(2)
    cols = [tuple(int(v) for v in c) for c in re.findall(r'C\((\d+),\s*(\d+),\s*(\d+)\)', rest)]
    t = {'name': name}
    for i, f in enumerate(FIELDS): t[f] = '#%02x%02x%02x' % cols[i]
    t['bars'] = ['#%02x%02x%02x' % c for c in cols[len(FIELDS):len(FIELDS) + 7]]
    extra = cols[len(FIELDS) + 7:]
    for f, c in zip(['limb', 'feet', 'more', 'tab'], extra): t[f] = '#%02x%02x%02x' % c
    themes.append(t)
assert len(themes) >= 4, 'could not read THEMES[] from ui.c'
json.dump({'themes': themes, 'order': [t['name'] for t in themes]}, open(os.path.join(out, 'themes.json'), 'w'), indent=2)

def rgb(h): return int(h[1:3], 16), int(h[3:5], 16), int(h[5:7], 16)
for t in themes:
    dark = sum(rgb(t['win'])) < 300
    # 0 background, 7 text; the rest from the theme's accents
    pal = [t['panel'], t['accent'], t['good'], t['warn'], t['sky'], t['lav'], t['teal'], t['text'],
           t['dim'], t['accentl'], t['mint'], t['yellow'], t['skyl'], t['accentl'] if dark else t['accentd'], t['teal'], t['text']]
    if t['name'] == 'Game Boy': pal[0] = t['win']
    r, g, b = zip(*[rgb(c) for c in pal])
    fn = re.sub(r'[^a-z0-9]+', '-', t['name'].lower()).strip('-')
    with open(os.path.join(out, 'console', fn + '.vtrgb'), 'w') as f:
        for ch in (r, g, b): f.write(','.join(str(v) for v in ch) + '\n')

# ---- the font ----
fh = open(os.path.join(libdir, 'font_m5x7.h')).read()
adv = [int(v) for v in re.search(r'M5_ADV\[224\] = \{([^}]*)\}', fh).group(1).split(',')]
rows_src = re.search(r'M5_ROWS\[224\]\[13\] = \{(.*)\};', fh, re.S).group(1)
glyphs = [[int(v, 16) for v in g.split(',')] for g in re.findall(r'\{([^{}]*)\}', rows_src)]
assert len(glyphs) == 224

def glyph_bits(ch):   # 13 rows of 16 bits, or empty
    return glyphs[ch - 32] if 32 <= ch < 256 else [0] * 13

# PSF2, 2x: 16 x 26 cells, glyphs centred on their advance
import struct
S, CW, CH = 2, 16, 26
bpr = (CW + 7) // 8
data = bytearray()
for ch in range(256):
    rows = glyph_bits(ch)
    a = adv[ch - 32] if 32 <= ch < 256 else 0
    off = max(0, (8 - a) // 2 + 1)
    for r in rows:
        for _ in range(S):
            bits = 0
            for x in range(8):
                if r & (0x8000 >> x):
                    for k in range(S):
                        px = (x + off) * S + k
                        if px < CW: bits |= 1 << (CW - 1 - px)
            data += bits.to_bytes(bpr, 'big')
utab = bytearray()
for ch in range(256):
    cps = [ch] if ch >= 32 else []
    if ch == 0x27: cps += [0x2018, 0x2019]
    if ch == 0x22: cps += [0x201c, 0x201d]
    if ch == 0x2d: cps += [0x2013, 0x2014, 0x2500]
    if ch == 0x7c: cps += [0x2502]
    if ch == 0x2b: cps += [0x253c, 0x250c, 0x2510, 0x2514, 0x2518, 0x251c, 0x2524, 0x252c, 0x2534]
    for cp in cps: utab += chr(cp).encode('utf-8')
    utab += b'\xff'
hdr = struct.pack('<IIIIIIII', 0x864ab572, 0, 32, 0x01, 256, CH * bpr, CH, CW)
open(os.path.join(out, 'm5x7-2x.psf'), 'wb').write(hdr + data + utab)

# BDF at 4x for GRUB
S = 4
with open(os.path.join(out, 'm5x7-4x.bdf'), 'w') as f:
    f.write('STARTFONT 2.1\nFONT -okos-m5x7-medium-r-normal--52-520-75-75-p-24-iso8859-1\nSIZE 52 72 72\n')
    f.write('FONTBOUNDINGBOX %d %d 0 %d\n' % (8 * S, 13 * S, -2 * S))
    f.write('STARTPROPERTIES 5\nPIXEL_SIZE 52\nFAMILY_NAME "m5x7"\nWEIGHT_NAME "Regular"\nFONT_ASCENT %d\nFONT_DESCENT %d\nENDPROPERTIES\n' % (11 * S, 2 * S))
    f.write('CHARS 224\n')
    for ch in range(32, 256):
        a = adv[ch - 32]
        f.write('STARTCHAR u%04x\nENCODING %d\nSWIDTH %d 0\nDWIDTH %d 0\nBBX %d %d 0 %d\nBITMAP\n' % (ch, ch, a * S * 1000 // 52, a * S, 8 * S, 13 * S, -2 * S))
        for r in glyph_bits(ch):
            bits = 0
            for x in range(8):
                if r & (0x8000 >> x):
                    for k in range(S): bits |= 1 << (8 * S - 1 - (x * S + k))
            line = '%0*X' % (8 * S // 4, bits)
            for _ in range(S): f.write(line + '\n')
        f.write('ENDCHAR\n')
    f.write('ENDFONT\n')
print('themes:', ', '.join(t['name'] for t in themes))

# ---- the terminal (foot): a fixed-width m5x7 at 2x, and colours per theme ----
S, CW, CH = 2, 16, 26
with open(os.path.join(out, 'm5x7-term.bdf'), 'w') as f:
    f.write('STARTFONT 2.1\nFONT -okos-m5x7 term-medium-r-normal--26-260-72-72-c-160-iso10646-1\nSIZE 26 72 72\n')
    f.write('FONTBOUNDINGBOX %d %d 0 %d\n' % (CW, CH, -2 * S))
    f.write('STARTPROPERTIES 7\nFAMILY_NAME "m5x7 Term"\nWEIGHT_NAME "Medium"\nSPACING "C"\nPIXEL_SIZE 26\nFONT_ASCENT %d\nFONT_DESCENT %d\nAVERAGE_WIDTH 160\nENDPROPERTIES\n' % (11 * S, 2 * S))
    f.write('CHARS 224\n')
    for ch in range(32, 256):
        a = adv[ch - 32]
        off = max(0, (8 - a) // 2 + 1)
        f.write('STARTCHAR u%04x\nENCODING %d\nSWIDTH %d 0\nDWIDTH %d 0\nBBX %d %d 0 %d\nBITMAP\n' % (ch, ch, CW * 1000 // 26, CW, CW, CH, -2 * S))
        for r in glyph_bits(ch):
            bits = 0
            for x in range(8):
                if r & (0x8000 >> x):
                    for k in range(S):
                        px = (x + off) * S + k
                        if px < CW: bits |= 1 << (CW - 1 - px)
            for _ in range(S): f.write('%04X\n' % bits)
        f.write('ENDCHAR\n')
    f.write('ENDFONT\n')
os.makedirs(os.path.join(out, 'foot'), exist_ok=True)
for t in themes:
    h = lambda c: t[c][1:]
    dark = sum(rgb(t['win'])) < 300
    bg = t['win'] if t['name'] == 'Game Boy' else t['panel']
    pal = [t['outline'] if not dark else t['shadow'], t['accent'], t['good'], t['warn'], t['sky'], t['lav'], t['teal'], t['text'],
           t['dim'], t['accentl'], t['mint'], t['yellow'], t['skyl'], t['accentl'] if dark else t['accentd'], t['teal'], t['text']]
    fn = re.sub(r'[^a-z0-9]+', '-', t['name'].lower()).strip('-')
    with open(os.path.join(out, 'foot', fn + '.ini'), 'w') as f:
        f.write('# okOS terminal, %s theme (made by tools/themes.py from libatv/ui.c)\n' % t['name'])
        f.write('[main]\nfont=m5x7 Term:pixelsize=26, DejaVu Sans Mono:pixelsize=19\npad=24x18\n[csd]\npreferred=none\nsize=0\n')
        f.write('[cursor]\ncolor=%s %s\n' % (h('panel') if not dark else h('win'), h('accent')))
        f.write('[colors]\nbackground=%s\nforeground=%s\n' % (bg[1:], h('text')))
        for i, c in enumerate(pal[:8]): f.write('regular%d=%s\n' % (i, c[1:]))
        for i, c in enumerate(pal[8:]): f.write('bright%d=%s\n' % (i, c[1:]))
        f.write('selection-background=%s\nselection-foreground=%s\n' % (h('hilite'), h('hitext')))

# ---- m5x7 as a TrueType font (each font pixel a square), monospace, for the terminal ----
# BDF bitmap fonts are refused by Ubuntu's fontconfig; an outline font works everywhere and is crisp at 2x (26 px).
try:
    from fontTools.fontBuilder import FontBuilder
    from fontTools.pens.ttGlyphPen import TTGlyphPen
    U = 100                       # font units per font pixel
    fb = FontBuilder(13 * U, isTTF=True)
    names = ['.notdef'] + ['u%04X' % c for c in range(32, 256)]
    fb.setupGlyphOrder(names)
    fb.setupCharacterMap({c: 'u%04X' % c for c in range(32, 256)})
    tglyphs, metrics = {}, {}
    def box(pen, x0, y0, x1, y1):
        pen.moveTo((x0, y0)); pen.lineTo((x0, y1)); pen.lineTo((x1, y1)); pen.lineTo((x1, y0)); pen.closePath()
    pen = TTGlyphPen(None); box(pen, 100, 0, 700, 900); tglyphs['.notdef'] = pen.glyph(); metrics['.notdef'] = (8 * U, 100)
    for ch in range(32, 256):
        rows = glyph_bits(ch); a = adv[ch - 32]; off = max(0, (8 - a) // 2 + 1)
        pen = TTGlyphPen(None); any_ = False
        for j, r in enumerate(rows):            # row 0 is the top; baseline after row 10 (11 px ascent)
            x = 0
            while x < 8:
                if r & (0x8000 >> x):
                    s0 = x
                    while x < 8 and r & (0x8000 >> x): x += 1
                    y1 = (11 - j) * U; box(pen, (s0 + off) * U, y1 - U, (x + off) * U, y1); any_ = True
                else: x += 1
        tglyphs['u%04X' % ch] = pen.glyph()
        metrics['u%04X' % ch] = (8 * U, 0)
    fb.setupGlyf(tglyphs)
    fb.setupHorizontalMetrics(metrics)
    fb.setupHorizontalHeader(ascent=11 * U, descent=-2 * U)
    fb.setupNameTable({'familyName': 'm5x7 Term', 'styleName': 'Regular', 'uniqueFontIdentifier': 'okOS m5x7 Term',
                       'fullName': 'm5x7 Term', 'psName': 'm5x7Term-Regular', 'version': 'Version 1.0',
                       'copyright': 'm5x7 by Daniel Linssen (managore.itch.io/m5x7); okOS monospace build'})
    fb.setupOS2(sTypoAscender=11 * U, sTypoDescender=-2 * U, usWinAscent=11 * U, usWinDescent=2 * U,
                xAvgCharWidth=8 * U)
    from fontTools.ttLib.tables.O_S_2f_2 import Panose
    pan = Panose(); pan.bFamilyType = 2; pan.bSerifStyle = pan.bWeight = pan.bContrast = pan.bStrokeVariation = pan.bArmStyle = pan.bLetterForm = pan.bMidline = pan.bXHeight = 0; pan.bProportion = 9
    fb.font['OS/2'].panose = pan
    fb.setupPost(isFixedPitch=1)
    fb.save(os.path.join(out, 'm5x7-term.ttf'))
except ImportError:
    print('fontTools missing: no m5x7-term.ttf (apt install python3-fonttools)')
