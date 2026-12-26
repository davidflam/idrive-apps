#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Measure panel pixels against the decoder input, including missed source ticks."""
import argparse
from concurrent.futures import ThreadPoolExecutor
import csv
import ctypes
import json
from pathlib import Path
import tempfile

import numpy as np

import map_sharpness
from map_lab import digest

W, H, WARM = 1920, 720, 12
STRIDE = W*H*3//2
RECORD = np.dtype([('tick', '<u4'), ('blocks', 'u1', W*H//2)])
CENTRE = (704, 160, 512, 384)


def source_tick(ticks, tick):
    # A late source update leaves the last committed picture on screen.
    index = int(np.searchsorted(ticks, tick, side='right')) - 1
    if index < 0:
        raise ValueError('no committed picture before requested tick')
    return index


def fade(rgb, rect):
    """Minimalist stepped side shader without foreground instruments."""
    def smooth(begin, end, p):
        x = np.clip((p-begin)/(end-begin), 0, 1)
        return x*x*(3-2*x)

    x, y, w, h = rect
    u = (np.arange(w, dtype=np.float32)+x+.5)[None, :, None]
    v = (np.arange(h, dtype=np.float32)+y+.5)[:, None, None]
    depth = np.maximum(0, 550-np.minimum(u, W-u))
    reach = 170-114*smooth(60, 430, v)
    alpha = .93*smooth(0, reach, depth)+.03*smooth(0, 400, depth)
    shade = ((1-smooth(110, 520, v))*np.array([.008, .032, .065], np.float32)
             + (1-smooth(0, 330, depth))*np.array([.015, .055, .105], np.float32))
    return np.rint(rgb*(1-alpha)+255*shade*alpha).astype(np.uint8)


class Replay:
    def __init__(self, lib, clip, packed, height, linear=False, fades=False):
        if (height not in (646, 720) or clip.stat().st_size % STRIDE
                or clip.stat().st_size <= STRIDE*WARM):
            raise ValueError('invalid panel height or NV12 size')
        self.raw = np.memmap(clip, mode='r', dtype='u1').reshape(-1, STRIDE)
        self.frames = len(self.raw) - WARM
        if not packed.stat().st_size or packed.stat().st_size % RECORD.itemsize:
            raise ValueError('empty or truncated packed trace')
        self.records = np.memmap(packed, mode='r', dtype=RECORD)
        self.ticks = self.records['tick']
        if (self.ticks[-1] >= self.frames or
                np.any(self.ticks[1:] <= self.ticks[:-1])):
            raise ValueError('invalid packed frame indices')
        self.height = height
        self.linear = linear
        self.fades = fades
        if fades and height != 646:
            raise ValueError('the side shader model requires a stepped panel')
        self.project = ctypes.CDLL(str(lib.resolve())).project_map
        buf = np.ctypeslib.ndpointer(dtype=np.uint8, flags='C_CONTIGUOUS')
        self.project.argtypes = [buf, buf] + [ctypes.c_uint]*5 + [ctypes.c_bool, ctypes.c_bool, buf, buf]
        self.project.restype = None

    def pair(self, tick, rect, sharp=False):
        x, y, w, h = rect
        if (min(x, y, tick) < 0 or min(w, h) < 8 or x+w > W or
                y+h > self.height or tick >= self.frames):
            raise ValueError('sample outside video or panel')
        idx = source_tick(self.ticks, tick)
        ref = np.empty((h, w, 3), dtype=np.uint8)
        out = np.empty_like(ref)
        self.project(self.raw[tick+WARM], self.records[idx]['blocks'],
                     x, y, w, h, self.height, sharp, self.linear, ref, out)
        if self.fades:
            ref, out = fade(ref, rect), fade(out, rect)
        return ref, out, int(self.ticks[idx])


def summarize(rows):
    return {key: dict(mean=float(np.mean(samples)), p05=float(np.percentile(samples, 5)),
                      p95=float(np.percentile(samples, 95)))
            for key in rows[0] if key not in ('tick', 'shown')
            for samples in [[row[key] for row in rows]]}


def score_run(run, rect, ticks, sharp, jobs):
    def sample(tick):
        ref, out, shown = run.pair(tick, rect, sharp)
        mse = float(np.mean((ref.astype(np.float32)-out)**2, dtype=np.float64))
        return dict(tick=tick, shown=shown, psnr=float(10*np.log10(255**2/max(1e-12, mse))),
                    **map_sharpness.score(ref, out))
    with ThreadPoolExecutor(max_workers=jobs) as pool:
        return list(pool.map(sample, ticks))


def perceptual(run, other, rect, ticks, sharp, jobs):
    # Feed source time, including repeated pictures where frames were lost.
    import torch
    from map_cvvdp import compare
    torch.set_num_threads(jobs)
    with tempfile.TemporaryDirectory() as folder:
        root = Path(folder)
        with (root/'base.ref.rgb').open('wb') as ref, (root/'base.rgb').open('wb') as base, \
                (root/'candidate.rgb').open('wb') as cand:
            for i in ticks:
                original, a, _ = other.pair(i, rect)
                expected, b, _ = run.pair(i, rect, sharp)
                if not np.array_equal(original, expected):
                    raise ValueError('inconsistent optical references')
                ref.write(original)
                base.write(a)
                cand.write(b)
        return compare(root, (len(ticks), rect[3], rect[2], 3), 12.3, .70, 300, 100, 1000)


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('packed', type=Path)
    ap.add_argument('--lib', type=Path, default=Path('build/host/map_project.so'))
    ap.add_argument('--clip', type=Path, default=Path('build/map-videos/google24.nv12'))
    ap.add_argument('--height', type=int, choices=[646, 720], required=True)
    ap.add_argument('--rect', type=int, nargs=4, default=CENTRE)
    ap.add_argument('--sharp', action='store_true', help='simulate the optional CAS shader')
    ap.add_argument('--linear', action='store_true', help='preview vertical linear sampling')
    ap.add_argument('--fades', action='store_true', help='apply the segmented dashboard side fades to both images')
    ap.add_argument('--jobs', type=int, default=3)
    ap.add_argument('--cvvdp-base', type=Path)
    ap.add_argument('--frames', type=int, nargs=2, metavar=('START', 'COUNT'))
    ap.add_argument('--out', type=Path, required=True)
    args = ap.parse_args()
    run = Replay(args.lib, args.clip, args.packed, args.height, args.linear, args.fades)
    start, count = args.frames or (0, run.frames)
    ticks = range(start, start+count)
    if start < 0 or start+count > run.frames or count <= 0 or (args.cvvdp_base and count < 2):
        ap.error('invalid frame range or too short for video comparison')
    rows = score_run(run, args.rect, ticks, args.sharp, args.jobs)
    summary = dict(clip=digest(args.clip), packed=digest(args.packed), height=args.height,
                   sharp=args.sharp, linear=args.linear, fades=args.fades, rect=args.rect,
                   start=start, frames=count,
                   stale=sum(r['tick'] != r['shown'] for r in rows), scores=summarize(rows))
    if args.cvvdp_base:
        other = Replay(args.lib, args.clip, args.cvvdp_base, args.height, fades=args.fades)
        summary['base'] = digest(args.cvvdp_base)
        summary['cvvdp'] = perceptual(run, other, args.rect, ticks, args.sharp, args.jobs)
    args.out.parent.mkdir(parents=True, exist_ok=True)
    with args.out.with_suffix('.csv').open('w') as out:
        wr = csv.DictWriter(out, fieldnames=rows[0])
        wr.writeheader()
        wr.writerows(rows)
    args.out.write_text(json.dumps(summary, indent=2, allow_nan=False)+'\n')
    print(args.out, summary['stale'], {k: round(v['mean'], 4) for k, v in summary['scores'].items()})
    if args.cvvdp_base:
        print(summary['cvvdp'])


if __name__ == '__main__':
    main()
