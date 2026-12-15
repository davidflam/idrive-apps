#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Compare map_bench --car runs with the last renderer session in a WOC archive."""
import argparse
import csv
import math
import re
import tarfile
from dataclasses import dataclass
from datetime import datetime
from pathlib import Path

SCENES = ('light', 'medium', 'busy', 'heavy', 'peak')
MAP = re.compile(
    r'map layer (\d+): 1920x720 at (\d+) fps, (\d+) frames, (\d+) bytes, '
    r'(\d+) holds in (\d+) ms, ([\d.]+) ms mean offer to flush, '
    r'blocks flat (\d+) two (\d+) luma (\d+) rgb (\d+) tail (\d+)')
CHROMA = re.compile(r'chroma layer (\d+): (\d+) blocks .*? t8=(\d+)/')
REGIONS = re.compile(r'regions layer (\d+): .*? s4=(\d+)/(\d+)/\d+/\d+/(\d+)/')
NATIVE = re.compile(
    r'native layer (\d+): (\d+) writes, mean ms plan ([\d.]+) mark ([\d.]+) '
    r'shift ([\d.]+) pack ([\d.]+) index ([\d.]+) upload ([\d.]+) flush ([\d.]+)')


@dataclass
class Window:
    frames: int
    payload: int
    holds: int
    ms: int
    age: float
    blocks: int
    rgb: int
    tail: int
    writes: int
    work: float
    samples: int = 0
    uv8: int = 0
    flat: int = 0
    le8: int = 0

    @property
    def scene(self):
        return SCENES[sum(self.blocks >= n*self.writes for n in (5000, 14000, 26000, 40000))]


def session(lines, fps):
    """The clock can reset at boot. Use rotation order and the last start marker."""
    pending, rows, version = {}, [], None
    chroma, regions = {}, {}
    prior = []
    for line in lines:
        if ' I start: cluster-render ' in line:
            next_version = line.split(' I start: cluster-render ')[1].split(',')[0]
            prior = rows if version == next_version else []
            version = next_version
            pending.clear()
            chroma.clear()
            regions.clear()
            rows = []
        m = MAP.search(line)
        if m:
            layer, target, frames, payload, holds, ms, age, *counts = m.groups()
            pending.pop(layer, None)
            chroma.pop(layer, None)
            regions.pop(layer, None)
            if int(target) == fps and int(ms):
                flat, two, luma, rgb, tail = map(int, counts)
                pending[layer] = (datetime.fromisoformat(line[:23]), int(frames), int(payload),
                                  int(holds), int(ms), float(age), flat+two+luma+rgb, rgb, tail)
        c = CHROMA.search(line)
        if c and c[1] in pending:
            chroma[c[1]] = (int(c[2]), int(c[3]))
        r = REGIONS.search(line)
        if r and r[1] in pending:
            regions[r[1]] = (int(r[2]), int(r[3]), int(r[4]))
        n = NATIVE.search(line)
        if n:
            layer, writes, *times = n.groups()
            pair = pending.pop(layer, None)
            if pair and int(writes):
                delay = (datetime.fromisoformat(line[:23]) - pair[0]).total_seconds()
                if 0 <= delay <= 1:
                    window = Window(*pair[1:], int(writes), sum(map(float, times)))
                    if layer in chroma and layer in regions and chroma[layer][0] == regions[layer][0]:
                        window.samples, window.uv8 = chroma[layer]
                        _, window.flat, window.le8 = regions[layer]
                    rows.append(window)
    if not rows:
        raise ValueError('no matched native map windows in the latest session at this fps')
    return version, rows, prior


def read_archive(path, fps):
    with tarfile.open(path, 'r:gz') as archive:
        files = {}
        cap = None
        for member in archive:
            if not member.isfile():
                continue
            name = Path(member.name).name
            match = re.fullmatch(r'cluster-render\.log(?:\.(\d+))?', name)
            if match:
                files[int(match[1] or 0)] = member
            if name == 'run-cluster-render-status.txt':
                first = archive.extractfile(member).read(256)
                cap_match = re.search(rb'upload: cap (\d+) KB/s', first)
                if cap_match:
                    cap = int(cap_match[1])
        # Read only the renderer logs. Never extract or copy private logs to the tree.
        lines = (line.decode('utf-8', errors='replace') for i in sorted(files, reverse=True)
                 for line in archive.extractfile(files[i]))
        version, rows, prior = session(lines, fps)
        return version, cap, rows, prior


def summary(rows):
    frames = sum(r.frames for r in rows)
    writes = sum(r.writes for r in rows)
    blocks = sum(r.blocks for r in rows)
    samples = sum(r.samples for r in rows)

    def percent(field):
        return 100*sum(getattr(r, field) for r in rows)/samples if samples else float('nan')

    return dict(uv8=percent('uv8'), flat=percent('flat'), le8=percent('le8'),
                fps=1000*frames/sum(r.ms for r in rows), frames=frames, writes=writes,
                holds=sum(r.holds for r in rows), kib=sum(r.payload for r in rows)/1024/writes,
                blocks=blocks/writes, rgb=100*sum(r.rgb for r in rows)/max(1, blocks),
                tail=100*sum(r.tail for r in rows)/max(1, blocks),
                age=sum(r.age*r.frames for r in rows)/max(1, frames),
                work=sum(r.work*r.writes for r in rows)/writes)


def load_bench(path, fps):
    result = {}
    with open(path, newline='') as f:
        for line in csv.DictReader(f):
            scene = line.pop('scene')
            row = {k: float(v) for k, v in line.items()}
            if (scene in result or any(not math.isfinite(v) for k, v in row.items() if k != "psnr") or
                    row['fps'] != fps or row['offers'] != fps*5 or
                    not 0 < row['writes'] <= row['offers'] or row['pixels'] != 1 or
                    row['settled'] != 1 or not row['psnr'] >= 32 or
                    not 0 < row['kib'] <= 675 or not 0 < row['blocks'] <= 86400 or
                    any(not 0 <= row[k] <= 100 for k in ('rgb', 'tail', 'uv8', 'flat', 'le8')) or
                    any(not row[k].is_integer() or row[k] < 0 for k in
                        ('writes', 'holds', 'direct', 'single', 'pair', 'square')) or
                    sum(row[k] for k in ('direct', 'single', 'pair', 'square')) != row['writes']):
                raise ValueError(f'{path}: invalid {scene} result')
            result[scene] = row
    if set(result) != set(SCENES):
        raise ValueError(f'{path}: missing or unexpected profiles')
    return result


def estimate(window, baseline, run):
    """Use the legacy block count as the common load axis for every build."""
    x = window.blocks/window.writes
    for left, right in zip(SCENES, SCENES[1:]):
        lo, hi = baseline[left]['blocks'], baseline[right]['blocks']
        if x <= hi:
            weight = max(0, (x-lo)/(hi-lo))
            return run[left]['kib']*(1-weight) + run[right]['kib']*weight
    return run[SCENES[-1]]['kib']


def error(rows, baseline):
    # Absolute errors before summation: opposite misses must not cancel.
    payload = sum(abs(r.payload - 1024*r.writes*estimate(r, baseline, baseline)) for r in rows)
    return 100*payload/sum(r.payload for r in rows)


def compare(rows, prior, baseline, pairs, current):
    if (any(baseline[s]['pair'] or baseline[s]['square'] or pairs[s]['square'] for s in SCENES)
            or not any(pairs[s]['pair'] for s in SCENES)
            or not any(current[s]['square'] for s in SCENES)):
        raise ValueError('expected legacy, pairs and squares CSVs in order')
    if any(baseline[a]['blocks'] >= baseline[b]['blocks'] for a, b in zip(SCENES, SCENES[1:])):
        raise ValueError('expected increasing calibration loads')
    for label, part in [('calibration', rows), ('previous session, same version', prior)]:
        if part:
            print(f'{label} ({len(part)} windows) legacy payload WAPE: {error(part, baseline):.1f}%')
    print('Legacy fit, simulated minus observed in percentage points')
    for scene in SCENES:
        part = [r for r in rows if r.scene == scene]
        if part:
            real = summary(part)
            print(f'{scene:8}', ' '.join(f'{k} {baseline[scene][k]-real[k]:+.1f}'
                                         for k in ('rgb', 'tail', 'uv8', 'flat', 'le8')))
    print('profile   legacy20 KiB/w   pair25 KiB/w   new25 KiB/w   change   writes A/B   new PSNR')
    for scene in SCENES:
        old, a, b = (v[scene] for v in (baseline, pairs, current))
        print(f"{scene:8} {old['kib']:14.1f} {a['kib']:14.1f} {b['kib']:13.1f} "
              f"{100*(b['kib']/a['kib']-1):+7.1f}% {a['writes']:6.0f}/{b['writes']:.0f} "
              f"{b['psnr']:10.1f}")
    # Preserve the car's observed spread inside each load band. Processing
    # and transmission can overlap. Test their budgets independently.
    totals = []
    for label, bench in [('pairs', pairs), ('squares', current)]:
        weighted = 0
        fits = within_bytes = within_time = 0
        for r in rows:
            ratio = estimate(r, baseline, bench)/estimate(r, baseline, baseline)
            need = r.payload/1024*ratio
            weighted += need
            bandwidth = need <= (5500*.90/25)*r.writes
            within_bytes += r.ms if bandwidth else 0
            within_time += r.ms if r.work <= 40 else 0
            fits += r.ms if bandwidth and r.work <= 40 else 0
        totals.append(weighted)
        duration = sum(r.ms for r in rows)
        print(f'{label}: {weighted/sum(r.writes for r in rows):.1f} KiB/write scaled, '
              f'logged time within mean budgets: bytes {100*within_bytes/duration:.1f}%, '
              f'stages {100*within_time/duration:.1f}%, both {100*fits/duration:.1f}%')
    print(f'Scaled payload change vs pairs: {100*(totals[1]/totals[0]-1):+.1f}%')
    print('Sensitivity only: unchanged car stage times, scaled bytes, 10% reserved. '
          'No capture, scanout, per-frame timestamps or prediction of displayed FPS.')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('archive')
    parser.add_argument('--fps', type=int, default=20)
    modes = parser.add_mutually_exclusive_group()
    modes.add_argument('--sequence', nargs=2, type=int, metavar=('START', 'COUNT'),
                       help='export zero-based window range as profile and duration in ms')
    modes.add_argument('--compare', nargs=3, metavar=('LEGACY20', 'PAIRS25', 'CURRENT25'))
    args = parser.parse_args()
    try:
        version, cap, rows, prior = read_archive(args.archive, args.fps)
        if args.sequence:
            start, count = args.sequence
            if start < 0 or count <= 0 or start+count > len(rows):
                raise ValueError(f'window range outside the {len(rows)} matched windows')
            for r in rows[start:start+count]:
                print(r.scene, r.ms)
            return
        print(f'Renderer {version or "unknown"}, 1920x720 at {args.fps} FPS, cap {cap} KiB/s')
        print('profile  windows  frames  writes  holds    FPS  KiB/write   blocks/w   RGB%  tail%  age ms  stage ms')
        for label in ('all', *SCENES):
            part = [r for r in rows if label == 'all' or r.scene == label]
            if part:
                print((f'{label:8} {len(part):7} ' + '{frames:7} {writes:7} {holds:6} {fps:6.2f} '
                       '{kib:10.1f} {blocks:10.0f} {rgb:6.1f} {tail:6.1f} {age:7.1f} {work:9.1f}')
                      .format(**summary(part)))
        if args.compare:
            if version != '0.9.132' or cap != 5500 or args.fps != 20:
                raise ValueError('comparison needs the 0.9.132 20 FPS, 5500 KiB/s calibration session')
            compare(rows, prior, *(load_bench(p, fps) for p, fps in zip(args.compare, (20, 25, 25))))
    except (ValueError, TypeError, OSError, KeyError, csv.Error, tarfile.TarError, ZeroDivisionError) as exc:
        parser.error(str(exc))


if __name__ == '__main__':
    main()
