#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Compare calibrated native replays with ColorVideoVDP on the host only."""
import argparse
import csv
from importlib.metadata import version
import json
import math
import os
from pathlib import Path
import subprocess
import tempfile

from map_lab import GOOGLE24, digest


def capture(binary, curve, clip, prefix, rect, frames):
    env = {k: v for k, v in os.environ.items() if not k.startswith('MAP_')}
    env.update(MAP_RD='1', MAP_V2='0', MAP_CACHE_MIB='0', MAP_CURVE=str(curve),
               MAP_RGB_PREFIX=str(prefix), MAP_RGB_RECT=','.join(map(str, rect)),
               MAP_RGB_FRAMES=','.join(map(str, frames)))
    run = subprocess.run([str(binary.resolve()), '--nv12', '24', str(clip), '--heavy'],
                         env=env, stdout=subprocess.PIPE, text=True, check=True)
    row, = csv.DictReader(run.stdout.splitlines())
    if (int(row['rd_plans']) == 0 or row['pixels'] != '1' or row['settled'] != '1' or
            int(row['fresh']) != 487 or int(row['replaced']) or int(row['holds']) or
            float(row['fresh_fps']) != 24 or not 0 < float(row['kib_s']) <= 4950):
        raise ValueError(f'{binary}: expected exact reconstruction, settling and 487 fresh ticks at 24 fps')
    return dict(binary_sha256=digest(binary), curve_sha256=digest(curve),
                rgb_sha256=digest(Path(str(prefix)+'.rgb')), fps=row['fresh_fps'],
                fresh=int(row['fresh']), kib_s=float(row['kib_s']), ssim=float(row['ssim']))


def validate_pair(folder, size):
    for name in ('base.rgb', 'base.ref.rgb', 'candidate.rgb', 'candidate.ref.rgb'):
        if (folder/name).stat().st_size != size:
            raise ValueError(f'{name}: incomplete RGB sequence')
    reference = digest(folder/'base.ref.rgb')
    if digest(folder/'candidate.ref.rgb') != reference:
        raise ValueError('replay references differ')
    return reference


def compare(folder, shape, diagonal, distance, peak, ambient, contrast):
    # Keep the optional ML stack out of normal tests and renderer builds.
    import numpy as np
    import pycvvdp
    import torch

    # Cropping does not enlarge the pixels. Use the full panel geometry.
    geometry = pycvvdp.vvdp_display_geometry((1920, 720), distance_m=distance,
                                             diagonal_size_inches=diagonal)
    display = pycvvdp.vvdp_display_photo_eotf(peak, contrast=contrast, E_ambient=ambient,
                                              source_colorspace='sRGB')
    metric = pycvvdp.cvvdp(display_geometry=geometry, display_photometry=display,
                           device=torch.device('cpu'), quiet=True, temp_padding='replicate')
    reference = np.fromfile(folder/'base.ref.rgb', dtype=np.uint8).reshape(shape)
    result = dict(diagonal_inches=diagonal, distance_m=distance, peak_cd_m2=peak,
                  ambient_lux=ambient, contrast=contrast, pixels_per_degree=geometry.get_ppd())
    with torch.no_grad():
        for name in ('base', 'candidate'):
            rgb = np.fromfile(folder/(name+'.rgb'), dtype=np.uint8).reshape(shape)
            score, _ = metric.predict(rgb, reference, dim_order='FHWC', frames_per_second=24)
            if not math.isfinite(float(score)):
                raise ValueError('non-finite ColorVideoVDP score')
            result[name] = float(score)
    result['delta_jod'] = result['candidate'] - result['base']
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for flag in ('base', 'candidate', 'base-curve', 'curve', 'out'):
        parser.add_argument('--'+flag, type=Path, required=True)
    parser.add_argument('--clip', type=Path, default=Path('build/map-videos/google24.nv12'))
    parser.add_argument('--rect', type=int, nargs=4, default=(704, 160, 512, 384), metavar=('X', 'Y', 'W', 'H'))
    parser.add_argument('--frames', type=int, nargs=2, default=(70, 24), metavar=('FIRST', 'COUNT'))
    parser.add_argument('--diagonal', type=float, default=12.3, help='panel diagonal in inches')
    parser.add_argument('--distance', type=float, default=.70, help='viewing distance in metres')
    parser.add_argument('--peak', type=float, default=300, help='peak luminance in cd/m²')
    parser.add_argument('--ambient', type=float, default=100, help='ambient light in lux')
    parser.add_argument('--contrast', type=float, default=1000)
    parser.add_argument('--sensitivity', action='store_true', help='also score two other viewing conditions')
    parser.add_argument('--threads', type=int, default=4)
    args = parser.parse_args()
    x, y, w, h = args.rect
    first, count = args.frames
    if min(x, y, first) < 0 or (x | y | w | h) % 4 or min(w, h) < 32 or x+w > 1920 or y+h > 720:
        parser.error('use an aligned panel crop at least 32x32 pixels')
    if count < 2 or first+count > 487 or args.threads < 1:
        parser.error('expected 2 or more consecutive measured frames and positive thread count')
    if (not all(math.isfinite(v) and v > 0 for v in (args.diagonal, args.distance, args.peak, args.contrast))
            or not math.isfinite(args.ambient) or args.ambient < 0 or args.contrast <= 1):
        parser.error('invalid physical display parameters')
    if digest(args.clip) != GOOGLE24:
        parser.error('use the pinned Google24 clip')
    import torch
    torch.set_num_threads(args.threads)
    args.out.parent.mkdir(parents=True, exist_ok=True)
    report = dict(cvvdp=version('cvvdp'), torch=torch.__version__, clip_sha256=GOOGLE24,
                  rect=args.rect, frames=args.frames, fps=24, scores=[])
    with tempfile.TemporaryDirectory(dir=args.out.parent) as temp:
        folder = Path(temp)
        for name, bench, curve in [('base', args.base, args.base_curve),
                                   ('candidate', args.candidate, args.curve)]:
            report[name] = capture(bench, curve, args.clip, folder/name, args.rect, args.frames)
        report['reference_sha256'] = validate_pair(folder, count*w*h*3)
        profiles = [(args.distance, args.peak, args.ambient)]
        if args.sensitivity:
            profiles.extend([(.55, 500, 500), (.85, 100, 5)])
        for distance, peak, ambient in profiles:
            result = compare(folder, (count, h, w, 3), args.diagonal, distance, peak, ambient, args.contrast)
            print(result, flush=True)
            report['scores'].append(result)
    args.out.write_text(json.dumps(report, indent=2, allow_nan=False)+'\n')
    if report['scores'][0]['delta_jod'] <= 0:
        raise SystemExit('ColorVideoVDP did not improve on the primary profile')


if __name__ == '__main__':
    main()
