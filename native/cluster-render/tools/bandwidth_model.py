#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
# Copyright (C) 2026 Robert Nisipeanu
"""The map's upload budget, worked out: what a frame costs in each codec at
each resolution, how much of it may change a frame for a frame rate at a
budget, and the most the pacer (kit/upload_pacer.h) lets go in a window.

  python3 tools/bandwidth_model.py                 # the tables
  python3 tools/bandwidth_model.py --fps 20 --budget 4500 --dirty 0.35

Payload bytes only, as the pacer charges them (a write's raw bytes, at the
flush that carries it): the scene actions' framing, vsomeipd's and TCP's
headers and the other participants' scenes on the same link come on top.
Every figure here is arithmetic, not a measurement."""
import argparse

KIB = 1024
RES = [(1920, 720), (1536, 576), (1280, 480), (960, 360)]
# bytes a pixel, as the textures hold them
CODECS = {
    'RGBA8': 4.0,
    'YUV420 exact': 1.5,
    'palette 6bpp': 0.75,      # palette_bytes: 3 texels (RGBA8) a 4 px row; + 256 B palette on a refit
    'packed 4bpp': 0.5,        # block_bytes: 8 bytes a 4x4 block
}
WHOLE_ONLY = set()             # codecs that can only send whole frames (none now)


def frame_kib(w, h, codec):
    return w * h * CODECS[codec] / KIB


def window_max_kib(rate_kib, burst_ms, window_ms, tick_kib):
    """The most the pacer lets go in window_ms: what it held (a burst), what
    it refills meanwhile, and one tick's writes over a positive allowance
    (every layer that saw it positive writes before any is charged)."""
    return rate_kib * burst_ms / 1000 + rate_kib * window_ms / 1000 + tick_kib


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--fps', type=float, default=30)
    ap.add_argument('--budget', type=float, nargs='*', default=[2000, 3000, 4500, 5500], help='KiB/s')
    ap.add_argument('--dirty', type=float, default=None, help='the share of a frame that changes, 0-1')
    ap.add_argument('--burst-ms', type=float, default=250)
    a = ap.parse_args()
    print('KiB a whole frame')
    print('  %-14s' % '' + ''.join('%12s' % ('%dx%d' % r) for r in RES))
    for c in CODECS:
        print('  %-14s' % c + ''.join('%12.1f' % frame_kib(w, h, c) for w, h in RES))
    print('\nthe share of a frame that may change at %g fps (KiB/s budget; >100%%: whole frames fit)' % a.fps)
    for c in ('palette 6bpp', 'packed 4bpp'):
        for b in a.budget:
            per = b / a.fps
            cells = []
            for w, h in RES:
                share = per / frame_kib(w, h, c)
                cells.append(('%11.0f%%' % (share * 100)) if c not in WHOLE_ONLY or share >= 1 else '%12s' % 'no')
            print('  %-14s %5d' % (c, b) + ''.join(cells))
    if a.dirty is not None:
        print('\nfps the budget allows with %.0f%% of each frame changing' % (a.dirty * 100))
        for c in ('palette 6bpp', 'packed 4bpp'):
            for b in a.budget:
                share = 1.0 if c in WHOLE_ONLY else a.dirty
                print('  %-14s %5d' % (c, b) + ''.join('%12.1f' % (b / (frame_kib(w, h, c) * share)) for w, h in RES))
    print('\nthe most the pacer lets go (KiB), burst %g ms, one tick writing a whole 1920x720 palette frame' % a.burst_ms)
    tick = frame_kib(1920, 720, 'palette 6bpp')
    for b in a.budget:
        print('  %5d KiB/s: in 100 ms %6.0f, 250 ms %6.0f, 1 s %6.0f, 10 s %7.0f (%.0f a second)' % (
            b, window_max_kib(b, a.burst_ms, 100, tick), window_max_kib(b, a.burst_ms, 250, tick),
            window_max_kib(b, a.burst_ms, 1000, tick), window_max_kib(b, a.burst_ms, 10000, tick),
            window_max_kib(b, a.burst_ms, 10000, tick) / 10))


if __name__ == '__main__':
    main()
