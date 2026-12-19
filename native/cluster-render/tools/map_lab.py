#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Screen native Google24 profiles. Never package or deploy a build."""
import csv
import hashlib
import math
import os
from pathlib import Path
import statistics
import subprocess

from check_google24 import check

GOOGLE24 = '5c850812005d5c90ff5a1b19e684a1a44cd0c5f0079b778f40f29206fec1ca46'


TICK_FIELDS = ('tick', 'source_ms', 'changed', 'fresh', 'bytes', 'blocks',
               'rgb', 'plan_ms', 'pack_ms', 'index_ms', 'work_ms',
               'psnr', 'ssim')


PERCEPTION_FIELDS = ('edge_recall', 'gradient_rel_error', 'temporal_luma_mae', 'opponent_mae')


def load_ticks(path, *, allow_gaps=False):
    with open(path, newline='') as source:
        reader = csv.DictReader(source)
        fields = tuple(reader.fieldnames or ())
        if fields not in (TICK_FIELDS, TICK_FIELDS + PERCEPTION_FIELDS):
            raise ValueError(f'{path}: expected {",".join(TICK_FIELDS)}')
        result = []
        for raw in reader:
            row = {key: (int(raw[key]) if key in
                    ('tick', 'source_ms', 'changed', 'fresh', 'bytes',
                     'blocks', 'rgb') else
                    float(raw[key]) if raw[key] else float('nan'))
                   for key in fields}
            result.append(row)
    if not result or any(right['tick'] <= left['tick'] or
                         (not allow_gaps and right['tick'] != left['tick']+1) or
                         right['source_ms'] < left['source_ms']
                         for left, right in zip(result, result[1:])):
        raise ValueError(f'{path}: invalid tick order or gap')
    return result


def digest(path):
    h = hashlib.sha256()
    with path.open('rb') as source:
        for block in iter(lambda: source.read(1024*1024), b''):
            h.update(block)
    return h.hexdigest()


def delivered_ticks(path):
    """Read a calibrated trace, where replaced source ticks create gaps."""
    return load_ticks(path, allow_gaps=True)


def run(binary, clip, output, v2, mib, curve=None, rd=0):
    env = {k: v for k, v in os.environ.items() if k not in
           ('MAP_CACHE_MIB', 'MAP_TRACE', 'MAP_CURVE', 'MAP_V2', 'MAP_RD')}
    env.update(MAP_V2=str(int(v2)), MAP_CACHE_MIB=str(mib), MAP_RD=str(rd))
    if curve:
        env['MAP_CURVE'] = str(curve)
    env['MAP_TRACE'] = str(output.with_suffix('.ticks'))
    proc = subprocess.run([str(binary.resolve()), '--nv12', '24', str(clip), '--heavy'],
                          env=env, text=True, stdout=subprocess.PIPE)
    output.write_text(proc.stdout)
    rows = list(csv.DictReader(proc.stdout.splitlines()))
    if len(rows) != 1 or proc.returncode not in (0, 1):
        raise RuntimeError(f'benchmark failed for {output}')
    row = rows[0]
    ticks = load_ticks(output.with_suffix('.ticks'), allow_gaps=bool(curve))
    if len(ticks) != int(row['ticks']) - int(row['replaced']):
        raise ValueError('incomplete per-tick trace')
    return row


def perceptual(ticks, complexity):
    """Score the delivered ticks selected by source-frame complexity."""
    by_tick = {int(row['tick']): row for row in ticks if int(row['fresh'])}
    if len(complexity) != 487 or set(by_tick) - set(range(len(complexity))):
        raise ValueError('perceptual inputs do not match Google24')

    scenarios = []
    for frames in (24, 48, 96):
        start = max(range(len(complexity)-frames+1),
                    key=lambda i: sum(complexity[i:i+frames]))
        scenarios.append((f'hardest-{frames}', list(range(start, start+frames))))
    scenarios.append(('hardest-10pct', sorted(range(len(complexity)),
                                               key=complexity.__getitem__)[-49:]))

    results = []
    for name, selected in scenarios:
        delivered = [by_tick[i] for i in selected if i in by_tick]
        similarity = statistics.mean(float(row['ssim']) for row in delivered) if delivered else 0
        # Average squared error in linear space before returning to dB.
        mse = statistics.mean(10 ** (-float(row['psnr'])/10) for row in delivered) if delivered else 1
        results.append(dict(scenario=name, start=min(selected), end=max(selected),
                            frames=len(selected), delivered=len(delivered),
                            complexity=statistics.mean(complexity[i] for i in selected),
                            psnr=-10 * math.log10(mse), ssim=similarity))
        for key in PERCEPTION_FIELDS:
            if delivered and key in delivered[0]:
                results[-1][key] = statistics.mean(row[key] for row in delivered)
    return results


def read_complexity(path):
    with path.open(newline='') as source:
        rows = list(csv.DictReader(source))
    if [int(row['tick']) for row in rows] != list(range(487)):
        raise ValueError('unexpected Google24 complexity fixture')
    return [int(row['changed']) for row in rows]


def write_perceptual(output, ticks, complexity):
    results = perceptual(ticks, complexity)
    with output.open('w', newline='') as target:
        fields = ('scenario', 'start', 'end', 'frames', 'delivered',
                  'complexity', 'psnr', 'ssim', *PERCEPTION_FIELDS, 'blocked_by')
        writer = csv.DictWriter(target, fields)
        writer.writeheader()
        for result in results:
            failures = []
            if result['delivered'] != result['frames']:
                failures.append('delivery')
            if not math.isfinite(result['ssim']) or result['ssim'] < .97:
                failures.append('SSIM')
            writer.writerow(dict(result, blocked_by=', '.join(failures)))
    return results


def issues(video, loop):
    problems = []
    try:
        check(video)
    except ValueError as error:
        problems.append(str(error))
    for result in (video, loop):
        if result['pixels'] != '1' or result['settled'] != '1':
            problems.append('reconstruction')
        if not float(result['psnr']) >= 35:
            problems.append('PSNR')
        if not float(result['ssim']) >= .97:
            problems.append('SSIM')
        if not 0 < float(result['kib_s']) <= 4950:
            problems.append('bandwidth')
    if int(loop['fresh']) != int(loop['ticks']) or int(loop['replaced']) or float(loop['fresh_fps']) < 24:
        problems.append('delivery')
    if not 0 < float(loop['model_p95_ms']) <= 50:
        problems.append('stage P95')
    if not 0 < float(loop['model_p99_ms']) <= 80:
        problems.append('stage P99')
    return list(dict.fromkeys(problems))
