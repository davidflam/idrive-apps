# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Robert Nisipeanu
"""Writes src/dash_font_inter.js: the readouts' glyphs (dashboard.js) as
pictures drawn from Inter Display (The Inter Project Authors, OFL-1.1;
package/LICENSE-OFL-1.1.txt), the head unit having no font of its own to
draw them from. Two sizes: the speed's and the gear's (a line BIG pixels
high, SemiBold) and everything else's (SMALL, Medium). Each glyph is a
full-line-height R8 picture; all of them deflated and in base64.

    python3 tools/make_dash_font.py [<folder of InterDisplay-*.otf>]

Needs Pillow. Run it again only to change the font, the sizes or the
characters; dash_font.js reads the file it writes."""
import base64
import json
import os
import sys
import zlib

from PIL import Image, ImageDraw, ImageFont

HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(HERE, '..', 'src', 'dash_font_inter.js')
FONTS = sys.argv[1] if len(sys.argv) > 1 else '/usr/share/fonts/opentype/inter'

BIG, BIG_CHARS = 120, '0123456789-PRNDMS '
SMALL, SMALL_CHARS = 60, '0123456789+-.,/:~°%BCDMNPRSWkhm '
# the share of the line the digits' height takes, and the supersampling
CAP_SHARE = 0.74
SS = 4


def draw(path, line, chars):
    probe = ImageFont.truetype(path, 100)
    x0, y0, x1, y1 = probe.getbbox('0', anchor='ls')
    em = round(100 * CAP_SHARE * line / (-y0))   # the digits CAP_SHARE of the line
    font = ImageFont.truetype(path, em * SS)
    _, top, _, _ = font.getbbox('0', anchor='ls')
    base = round((line * SS - top) / 2)          # the digits centred in the line
    out = []
    for c in chars:
        adv = font.getlength(c) / SS
        bx0, _, bx1, _ = font.getbbox(c, anchor='ls') if c != ' ' else (0, 0, 0, 0)
        left = int(bx0 // SS) - 1
        w = max(1, int(-(-(bx1 / SS) // 1)) - left + 1)
        img = Image.new('L', (w * SS, line * SS), 0)
        if c != ' ':
            ImageDraw.Draw(img).text((-left * SS, base), c, font=font, fill=255, anchor='ls')
        img = img.resize((w, line), Image.LANCZOS)
        out.append({'char': c, 'w': w, 'h': line, 'left': left, 'advance': round(adv),
                    'pixels': img.tobytes()})
    return out


def pack(glyphs):
    meta = [{k: g[k] for k in ('char', 'w', 'h', 'left', 'advance')} for g in glyphs]
    blob = base64.b64encode(zlib.compress(b''.join(g['pixels'] for g in glyphs), 9)).decode()
    return meta, blob


def main():
    big = pack(draw(os.path.join(FONTS, 'InterDisplay-SemiBold.otf'), BIG, BIG_CHARS))
    small = pack(draw(os.path.join(FONTS, 'InterDisplay-Medium.otf'), SMALL, SMALL_CHARS))
    with open(OUT, 'w') as f:
        f.write('// SPDX-License-Identifier: OFL-1.1\n')
        f.write('// Glyph pictures drawn from Inter Display, Copyright 2016-2023 The Inter Project Authors\n')
        f.write('// (https://github.com/rsms/inter); OFL-1.1, package/LICENSE-OFL-1.1.txt.\n')
        f.write('// Written by tools/make_dash_font.py: do not edit.\n')
        f.write("'use strict';\n\n")
        for name, line, (meta, blob) in (('BIG', BIG, big), ('SMALL', SMALL, small)):
            f.write('exports.%s = { line: %d, glyphs: %s,\n    data: %s };\n' %
                    (name, line, json.dumps(meta, ensure_ascii=True), json.dumps(blob)))
    print(OUT, os.path.getsize(OUT))


main()
