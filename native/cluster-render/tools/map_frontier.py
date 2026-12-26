#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Compare native encoders against the same measured CPU pressure timelines."""
import argparse
import csv
import json
import os
from pathlib import Path
from statistics import median
import subprocess

import map_lab
import map_field
from map_queue import archive_bursts, FIELDS, write_curve


def screening(native, stats, hard):
    # A Pareto point can still fail. This is a necessary screen on a short
    # strip, never authorization to release or a claim of phone equivalence.
    failures = map_lab.issues(native, native)
    if any(r['delivered'] != r['frames'] or r['ssim'] < .97 for r in hard):
        failures.append('hard windows')
    for key, threshold in [('ssim', .97), ('ms_ssim', .98), ('edge_contrast_ratio', .95)]:
        if not stats[key]['p05'] >= threshold:
            failures.append('strip P05 '+key)
    return ', '.join(failures)


def invoke(binary, clip, path, height, curve=None):
    env = {k: v for k, v in os.environ.items() if not k.startswith('MAP_')}
    env.update(MAP_PANEL_HEIGHT=str(height), MAP_RD='1')
    if curve:
        env.update(MAP_CURVE=str(curve), MAP_TRACE=str(path.with_suffix('.ticks')),
                   MAP_PACKED_TRACE=str(path.with_suffix('.packed')))
    cmd = [str(binary.resolve()), '--nv12', '24', str(clip), '--heavy']
    proc = subprocess.run(cmd, env=env, stdout=subprocess.PIPE, text=True)
    path.write_text(proc.stdout)
    row, = csv.DictReader(proc.stdout.splitlines())
    # The native command also returns 1 when PSNR <32. Keep rejected
    # variants in the report, without counting them as successful.
    if (proc.returncode not in (0, 1) or row['pixels'] != '1' or row['settled'] != '1'
            or int(row['ticks']) != 487 or not int(row['rd_plans'])
            or (proc.returncode and float(row['psnr']) > 32)):
        raise ValueError(f'failed native replay {path}')
    return row


def prices(samples, model, mode='separate'):
    # In a fused build most fit time is recorded under plan. Price their
    # sum against the same combined field cost, including both slopes.
    # ReplayClock charges changes to block count separately.
    if mode not in ('separate', 'index', 'fused'):
        raise ValueError('unknown pricing mode')
    stages = {'plan': 0, 'pack': 2, 'index': 3}

    def unit(row, keys):
        blocks = float(row['blocks'])
        estimate = sum(model.cpu[stages[k]][0] + model.cpu[stages[k]][1]*blocks for k in keys)
        return sum(float(row[k]) for k in keys)/estimate

    def ratio(rows, key):
        if mode == 'index' and key != 'index':
            return 1.
        keys = ('plan', 'pack') if mode == 'fused' and key != 'index' else (key,)
        return median(unit(r, keys) for r in rows)/median(unit(r, keys) for r in samples[0])

    return [{k: ratio(rows, k) for k in FIELDS} for rows in samples]


def frontier(rows):
    """Maximise delivery and lower-tail SSIM, minimise traffic and HFEN."""
    def vector(row):
        return (row['fps'], row['p05_ssim'], -row['kib_s'], -row['hfen'])
    def dominates(a, b):
        x, y = vector(a), vector(b)
        return x != y and all(l >= r for l, r in zip(x, y))
    for r in rows:
        r['pareto'] = not any(dominates(other, r) for other in rows)


def main():
    import map_optics as optics
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('bench', type=Path, nargs='+', help='reference followed by candidate binaries')
    ap.add_argument('--clip', type=Path, default=Path('build/map-videos/google24.nv12'))
    ap.add_argument('--height', type=int, choices=[646, 720], default=646)
    ap.add_argument('--archive', type=Path, required=True)
    ap.add_argument('--out', type=Path, required=True)
    ap.add_argument('--lib', type=Path, default=Path('build/host/map_project.so'))
    ap.add_argument('--linear', action='store_true', help='also score two-tap sampling')
    ap.add_argument('--pricing', choices=('separate', 'index', 'fused'), default='separate',
                    help='reprice changed stages only, combining scan and fit for fused jobs')
    args = ap.parse_args()
    if map_lab.digest(args.clip) != map_lab.GOOGLE24:
        ap.error('expected pinned Google24')
    args.out.mkdir(parents=True, exist_ok=True)
    model, runs, info, _ = map_field.calibrate(args.archive, stepped=True)
    if 'baseline' not in info:
        ap.error('use the December 20 or 22 shared-planner drive')
    info['archive_sha256'] = map_lab.digest(args.archive)
    info['burst_sequence'], bursts = archive_bursts(args.archive, info)
    complexity = map_lab.read_complexity(Path(__file__).with_name('google24_complexity.csv'))
    samples = [[] for _ in args.bench]
    for i in range(1, 4):
        for j in list(range(len(samples)))[::1 if i % 2 else -1]:
            path = args.out/f'time-{j}-{i}.csv'
            samples[j].append(invoke(args.bench[j], args.clip, path, args.height))
    factors = prices(samples, model, args.pricing)
    info.update(pricing=args.pricing, binaries=[map_lab.digest(p) for p in args.bench], scale=factors,
                height=args.height, projection=map_lab.digest(args.lib), clip=map_lab.GOOGLE24)
    (args.out/'inputs.json').write_text(json.dumps(info, indent=2)+'\n')
    nominal = runs[len(runs)//2]
    results = []
    for case in ('nominal', 'peak', 'bursts'):
        group = []
        for j, binary in enumerate(args.bench):
            path = args.out/f'{j}-{case}.csv'
            curve = path.with_suffix('.curve')
            write_curve(curve, model, runs[-1] if case == 'peak' else nominal, factors[j],
                        stretch=bursts if case == 'bursts' else None)
            row = invoke(binary, args.clip, path, args.height, curve)
            ticks = map_lab.load_ticks(path.with_suffix('.ticks'), allow_gaps=True)
            if len(ticks) != 487-int(row['replaced']):
                raise ValueError('incomplete tick trace')
            hard = map_lab.perceptual(ticks, complexity)
            for linear in ([False, True] if args.linear and args.height == 646 else [False]):
                replay = optics.Replay(args.lib, args.clip, path.with_suffix('.packed'), args.height, linear)
                # The hardest 24 contiguous ticks across both gradients.
                # No foreground instruments are drawn in the simulation.
                replay.fades = args.height == 646
                if len(replay.records) != int(row['writes']):
                    raise ValueError('incomplete packed trace')
                scores = optics.score_run(replay, (0, 270, 1920, 96), range(70, 94), False, 2)
                stats = optics.summarize(scores)
                r = dict(case=case, variant=j, linear=linear, fps=float(row['fresh_fps']),
                         fresh=int(row['fresh']), kib_s=float(row['kib_s']),
                         strip_stale=sum(s['tick'] != s['shown'] for s in scores),
                         p05_ssim=stats['ssim']['p05'], hfen=stats['hfen']['mean'],
                         ms_ssim=stats['ms_ssim']['mean'], gradient=stats['gradient_retention']['mean'],
                         packed_psnr=float(row['psnr']), max_gap_ms=int(row['gap_max_ms']),
                         blocked_by=screening(row, stats, hard))
                group.append(r)
                print(r, flush=True)
        frontier(group)
        results.extend(group)
        with (args.out/'frontier.csv').open('w', newline='') as out:
            writer = csv.DictWriter(out, fieldnames=results[0])
            writer.writeheader()
            writer.writerows(results)


if __name__ == '__main__':
    main()
