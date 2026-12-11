// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Robert Nisipeanu
/**
 * The readouts' fonts (dashboard.js): Inter Display's glyphs, drawn ahead
 * of time (interGlyphs, dash_font_inter.js), and strokes drawn here: the
 * battery the readouts show, and a fallback font. Each glyph is a few polylines on a 10 x 16 grid (the
 * line's top at 0, the baseline at 14), stroked with a soft edge into an R8
 * bitmap, for cluster_render_text.js's Font.fromGlyphs. Only the
 * characters the readouts use: digits, - . , / ° %, C, D, M, N, P, R, S, h,
 * k, m, a battery (U+25AE) and the space.
 */
'use strict';

/* the glyphs: their strokes, each a polyline of [x, y], and their advance
 * in grid units (12 by default) */
const STROKES = {
    '0': [[[2, 2], [8, 2], [8, 14], [2, 14], [2, 2]]],
    '1': [[[3, 4], [5.5, 2], [5.5, 14]], [[3, 14], [8, 14]]],
    '2': [[[2, 2], [8, 2], [8, 8], [2, 8], [2, 14], [8, 14]]],
    '3': [[[2, 2], [8, 2], [8, 14], [2, 14]], [[3, 8], [8, 8]]],
    '4': [[[2, 2], [2, 8], [8, 8]], [[8, 2], [8, 14]]],
    '5': [[[8, 2], [2, 2], [2, 8], [8, 8], [8, 14], [2, 14]]],
    '6': [[[8, 2], [2, 2], [2, 14], [8, 14], [8, 8], [2, 8]]],
    '7': [[[2, 2], [8, 2], [8, 14]]],
    '8': [[[2, 2], [8, 2], [8, 14], [2, 14], [2, 2]], [[2, 8], [8, 8]]],
    '9': [[[8, 8], [2, 8], [2, 2], [8, 2], [8, 14], [2, 14]]],
    '-': [[[2.5, 8], [7.5, 8]]],
    '.': [[[2, 13.6], [2.4, 13.6]]],
    ',': [[[2.4, 13], [2.4, 14], [1.4, 16]]],
    ':': [[[2, 7], [2.4, 7]], [[2, 13.6], [2.4, 13.6]]],
    '+': [[[1.5, 9], [8.5, 9]], [[5, 5.5], [5, 12.5]]],
    '~': [[[1, 9.5], [3, 8], [5, 9.5], [7, 11], [9, 9.5]]],
    'W': [[[0.5, 2], [2.6, 14], [5, 5], [7.4, 14], [9.5, 2]]],
    '/': [[[8, 2], [2, 14]]],
    '°': [[[2, 2], [5, 2], [5, 5], [2, 5], [2, 2]]],
    'B': [[[2, 2], [6.5, 2], [7.5, 3], [7.5, 7], [6.5, 8], [2, 8]], [[6.5, 8], [8, 9.5], [8, 13], [7, 14], [2, 14], [2, 2]]],
    'C': [[[8, 2], [2, 2], [2, 14], [8, 14]]],
    'D': [[[2, 2], [6, 2], [8, 4], [8, 12], [6, 14], [2, 14], [2, 2]]],
    'M': [[[2, 14], [2, 2], [5, 8], [8, 2], [8, 14]]],
    'N': [[[2, 14], [2, 2], [8, 14], [8, 2]]],
    'P': [[[2, 14], [2, 2], [8, 2], [8, 8], [2, 8]]],
    'R': [[[2, 14], [2, 2], [8, 2], [8, 8], [2, 8]], [[5, 8], [8, 14]]],
    'S': [[[8, 2], [2, 2], [2, 8], [8, 8], [8, 14], [2, 14]]],
    'h': [[[2, 2], [2, 14]], [[2, 7], [8, 7], [8, 14]]],
    'k': [[[2, 2], [2, 14]], [[7.5, 7], [2, 11]], [[4.4, 9.7], [8, 14]]],
    'm': [[[2, 14], [2, 7], [8, 7], [8, 14]], [[5, 7], [5, 14]]],
    '%': [[[2, 2], [4, 2], [4, 5], [2, 5], [2, 2]], [[6, 11], [8, 11], [8, 14], [6, 14], [6, 11]], [[8, 2], [2, 14]]],
    /* a battery, for the battery's readout */
    '\u25AE': [[[1, 6.5], [10.5, 6.5], [10.5, 12.5], [1, 12.5], [1, 6.5]], [[12, 8.6], [12, 10.4]], [[2.9, 9.5], [6.5, 9.5]]],
    ' ': []
};
const ADVANCE = { '.': 5, ',': 5, ':': 5, '°': 8.5, ' ': 6, '/': 10, '1': 11, '\u25AE': 16 };
const GRID_H = 16;
const STROKE = 1.7;   /* the stroke's width, in grid units */

function segDist(px, py, a, b) {
    const dx = b[0] - a[0], dy = b[1] - a[1];
    const len = dx * dx + dy * dy;
    let t = len ? ((px - a[0]) * dx + (py - a[1]) * dy) / len : 0;
    t = t < 0 ? 0 : t > 1 ? 1 : t;
    const x = a[0] + t * dx - px, y = a[1] + t * dy - py;
    return Math.sqrt(x * x + y * y);
}

/* The glyphs at lineHeight pixels: [{ char, w, h, top, advance, pixels }];
 * only those of chars when given. */
function glyphs(lineHeight, chars) {
    const s = lineHeight / GRID_H;   /* pixels per grid unit */
    const half = STROKE * s / 2;
    return Object.keys(STROKES).filter((c) => !chars || chars.indexOf(c) >= 0).map((c) => {
        const adv = Math.round((ADVANCE[c] || 12) * s);
        const w = Math.max(1, Math.ceil(Math.max(10, ADVANCE[c] || 0) * s)), h = lineHeight;
        const px = Buffer.alloc(w * h);
        const lines = STROKES[c];
        for (let y = 0; y < h; y++) {
            for (let x = 0; x < w; x++) {
                const gx = (x + 0.5) / s, gy = (y + 0.5) / s;
                let d = Infinity;
                lines.forEach((pl) => {
                    for (let i = 0; i + 1 < pl.length; i++) {
                        d = Math.min(d, segDist(gx, gy, pl[i], pl[i + 1]) * s);
                    }
                });
                const a = half - d + 0.5;
                px[y * w + x] = a <= 0 ? 0 : a >= 1 ? 255 : Math.round(a * 255);
            }
        }
        return { char: c, w: w, h: h, left: 0, top: 0, advance: adv, pixels: px };
    });
}

/* Inter Display's glyphs (dash_font_inter.js, tools/make_dash_font.py):
 * which 'BIG' (the speed's and the gear's) or 'SMALL' (everything else's,
 * with the battery drawn here) -> { line, glyphs } for Font.fromGlyphs. */
function interGlyphs(which) {
    const f = require('./dash_font_inter.js')[which];
    const px = require('zlib').inflateSync(Buffer.from(f.data, 'base64'));
    let at = 0;
    const out = f.glyphs.map((g) => {
        const n = g.w * g.h;
        const r = { char: g.char, w: g.w, h: g.h, left: g.left, top: 0, advance: g.advance, pixels: px.slice(at, at + n) };
        at += n;
        return r;
    });
    if (at !== px.length) {
        throw new Error('dash_font_inter.js: ' + which + ' does not match its pictures');
    }
    return { line: f.line, glyphs: which === 'SMALL' ? out.concat(glyphs(f.line, '\u25AE')) : out };
}

module.exports = { glyphs, interGlyphs, CHARS: Object.keys(STROKES).join('') };
