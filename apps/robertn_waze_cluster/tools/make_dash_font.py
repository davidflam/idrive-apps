# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Robert Nisipeanu
"""Writes src/dash_font_inter.js: the readouts' glyphs (dashboard.js) as
pictures drawn from Inter Display (The Inter Project Authors, OFL-1.1;
package/LICENSE-OFL-1.1.txt), the head unit having no font of its own to
draw them from. Three: the speed's and the gear's (a line BIG pixels
high, SemiBold), the other readouts' (SMALL, Medium), and the song's
(TEXT, Medium: every Latin-1 letter and the usual punctuation, a line with
room above and below the letters for accents and descenders, the Hebrew
letters from Noto Sans Hebrew, and a note, drawn here, as Inter has none). Each glyph is a
full-line-height R8 picture; all of them deflated and in base64.

    python3 tools/make_dash_font.py [<folder of InterDisplay-*.otf> [<NotoSansHebrew-Medium.ttf>]]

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
# the song's: a line TEXT high, the letters TEXT_EM pixels, their baseline
# TEXT_BASE from the top
TEXT, TEXT_EM, TEXT_BASE = 40, 30, 31
NOTE = '\u266a'
TEXT_CHARS = (''.join(chr(c) for c in range(0x20, 0x7f)) + ''.join(chr(c) for c in range(0xa1, 0x100) if c != 0xad) +
              '\u2026\u2013\u2014\u2018\u2019\u201c\u201d\u2022' + NOTE)
# Hebrew, which Inter has not: its letters (the final forms too), maqaf,
# geresh and gershayim, drawn from Noto Sans Hebrew (The Noto Project
# Authors, OFL-1.1) as large as Inter's letters; dashboard.js writes them
# right to left
HEBREW_CHARS = ''.join(chr(c) for c in range(0x5d0, 0x5eb)) + '\u05be\u05f3\u05f4'
HEBREW = sys.argv[2] if len(sys.argv) > 2 else '/usr/share/fonts/truetype/noto/NotoSansHebrew-Medium.ttf'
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


def note(line, base, em):
    """The note (Inter has none): a head, a stem and a flag, em high."""
    w = round(em * 0.62)
    img = Image.new('L', (w * SS, line * SS), 0)
    d = ImageDraw.Draw(img)
    b, h = base * SS, em * 0.72 * SS
    hx, hy, rx, ry = 0.36 * w * SS, b - 0.13 * em * SS, 0.26 * w * SS, 0.19 * em * SS
    d.ellipse((hx - rx, hy - ry, hx + rx, hy + ry), fill=255)
    sx = hx + rx - 0.09 * w * SS
    d.rectangle((sx, b - h, sx + 0.12 * w * SS, hy), fill=255)
    d.polygon([(sx, b - h), (sx + 0.55 * w * SS, b - h + 0.32 * em * SS), (sx + 0.5 * w * SS, b - h + 0.45 * em * SS),
               (sx + 0.08 * w * SS, b - h + 0.22 * em * SS)], fill=255)
    img = img.resize((w, line), Image.LANCZOS)
    return {'char': NOTE, 'w': w, 'h': line, 'left': 0, 'advance': w + 2, 'pixels': img.tobytes()}


def draw_text(path, line, em, base, chars):
    """The song's glyphs: letters em pixels, their baseline base below the
    line's top."""
    font = ImageFont.truetype(path, em * SS)
    out = []
    for c in chars:
        if c == NOTE:
            out.append(note(line, base, em))
            continue
        adv = font.getlength(c) / SS
        bx0, _, bx1, _ = font.getbbox(c, anchor='ls') if c != ' ' else (0, 0, 0, 0)
        left = int(bx0 // SS) - 1
        w = max(1, int(-(-(bx1 / SS) // 1)) - left + 1)
        img = Image.new('L', (w * SS, line * SS), 0)
        if c != ' ':
            ImageDraw.Draw(img).text((-left * SS, base * SS), c, font=font, fill=255, anchor='ls')
        img = img.resize((w, line), Image.LANCZOS)
        out.append({'char': c, 'w': w, 'h': line, 'left': left, 'advance': round(adv), 'pixels': img.tobytes()})
    return out


def pack(glyphs):
    meta = [{k: g[k] for k in ('char', 'w', 'h', 'left', 'advance')} for g in glyphs]
    blob = base64.b64encode(zlib.compress(b''.join(g['pixels'] for g in glyphs), 9)).decode()
    return meta, blob


def main():
    big = pack(draw(os.path.join(FONTS, 'InterDisplay-SemiBold.otf'), BIG, BIG_CHARS))
    small = pack(draw(os.path.join(FONTS, 'InterDisplay-Medium.otf'), SMALL, SMALL_CHARS))
    text = pack(draw_text(os.path.join(FONTS, 'InterDisplay-Medium.otf'), TEXT, TEXT_EM, TEXT_BASE, TEXT_CHARS) +
                draw_text(HEBREW, TEXT, TEXT_EM, TEXT_BASE, HEBREW_CHARS))
    with open(OUT, 'w') as f:
        f.write('// SPDX-License-Identifier: OFL-1.1\n')
        f.write('// Glyph pictures drawn from Inter Display, Copyright 2016-2023 The Inter Project Authors\n')
        f.write('// (https://github.com/rsms/inter); OFL-1.1, package/LICENSE-OFL-1.1.txt.\n')
        f.write('// Hebrew glyph pictures drawn from Noto Sans Hebrew, Copyright 2022 The Noto Project Authors\n')
        f.write('// (https://github.com/notofonts/hebrew); OFL-1.1.\n')
        f.write('// Written by tools/make_dash_font.py: do not edit.\n')
        f.write("'use strict';\n\n")
        for name, line, (meta, blob) in (('BIG', BIG, big), ('SMALL', SMALL, small), ('TEXT', TEXT, text)):
            f.write('exports.%s = { line: %d, glyphs: %s,\n    data: %s };\n' %
                    (name, line, json.dumps(meta, ensure_ascii=True), json.dumps(blob)))
    print(OUT, os.path.getsize(OUT))


main()
