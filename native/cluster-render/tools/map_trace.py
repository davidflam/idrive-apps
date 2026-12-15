#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Compare map_bench --car runs with the last renderer session in a WOC archive."""
import argparse
import csv
import math
import re
import statistics
import tarfile
from dataclasses import dataclass
from datetime import datetime, timezone
from pathlib import Path

from check_google24 import check as check_google24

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
    plan: float = 0
    mark: float = 0
    shift: float = 0
    pack: float = 0
    index: float = 0
    upload: float = 0
    flush: float = 0
    samples: int = 0
    uv8: int = 0
    flat: int = 0
    le8: int = 0
    ended: float = 0
    layer: int = 0
    pid: int = 0
    cpu_ms: float = 0
    queue_ms: float = 0
    sample_ms: float = 0

    @property
    def scene(self):
        return SCENES[sum(self.blocks >= n*self.writes for n in (5000, 14000, 26000, 40000))]


def session(lines, fps):
    """The clock can reset at boot. Use rotation order and the last start marker."""
    pending, rows, version, pid = {}, [], None, 0
    chroma, regions = {}, {}
    prior = []
    for line in lines:
        if ' I start: cluster-render ' in line:
            next_version = line.split(' I start: cluster-render ')[1].split(',')[0]
            prior = rows if version == next_version else []
            version = next_version
            process = re.search(r', pid (\d+)', line)
            pid = int(process[1]) if process else 0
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
                ended = datetime.fromisoformat(line[:23]).replace(tzinfo=timezone.utc).timestamp()
                pending[layer] = (ended, int(frames), int(payload), int(holds), int(ms),
                                  float(age), flat+two+luma+rgb, rgb, tail, int(layer), pid)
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
                delay = datetime.fromisoformat(line[:23]).replace(tzinfo=timezone.utc).timestamp() - pair[0]
                if 0 <= delay <= 1:
                    stages = tuple(map(float, times))
                    window = Window(*pair[1:9], int(writes), sum(stages), *stages,
                                    ended=pair[0], layer=pair[9], pid=pair[10])
                    if layer in chroma and layer in regions and chroma[layer][0] == regions[layer][0]:
                        window.samples, window.uv8 = chroma[layer]
                        _, window.flat, window.le8 = regions[layer]
                    rows.append(window)
    if not rows:
        raise ValueError('no matched native map windows in the latest session at this fps')
    return version, rows, prior


def _samples(lines):
    """Read main-thread run-queue data from the journal keeper samples."""
    result = []
    for line in lines:
        stamp = re.match(r'(\d{4}-\d\d-\d\dT\d\d:\d\d:\d\d\.\d+)', line)
        elapsed = re.search(r'\bdt=(\d+)', line)
        process = re.search(r'\bcluster-render/(\d+):[\d.]+/[\d.]+\[([^]]*)\]', line)
        if not (stamp and elapsed and process):
            continue
        main = re.search(r'(?:^| )' + re.escape(process[1]) + r':([\d.]+)/([\d.]+)(?: |$)',
                         process[2])
        if main:
            result.append((datetime.fromisoformat(stamp[1]).replace(tzinfo=timezone.utc).timestamp(), int(elapsed[1]),
                           int(process[1]), float(main[1]), float(main[2])))
    return result


def _scheduler(rows, samples):
    """Associate each approximately five-second renderer window with samples."""
    previous = {}
    for row in rows:
        prior = previous.get((row.pid, row.layer), 0)
        start = prior if 0 < row.ended-prior < 7 else row.ended-row.ms/1000
        matched = [s for s in samples if s[2] == row.pid and start < s[0] <= row.ended]
        row.sample_ms = sum(s[1] for s in matched)
        row.cpu_ms = sum(s[3] for s in matched)
        row.queue_ms = sum(s[4] for s in matched)
        previous[row.pid, row.layer] = row.ended


def read_archive(path, fps):
    with tarfile.open(path, 'r:gz') as archive:
        files, sample_files = {}, {}
        cap = None
        for member in archive:
            if not member.isfile():
                continue
            name = Path(member.name).name
            match = re.fullmatch(r'cluster-render\.log(?:\.(\d+))?', name)
            if match:
                files[int(match[1] or 0)] = member
            sample = re.fullmatch(r'samples\.log(?:\.(\d+))?', name)
            if sample:
                sample_files[int(sample[1] or 0)] = member
            if name == 'run-cluster-render-status.txt':
                first = archive.extractfile(member).read(256)
                cap_match = re.search(rb'upload: cap (\d+) KB/s', first)
                if cap_match:
                    cap = int(cap_match[1])
        # Read renderer and scheduler samples in memory. Keep private logs out of the tree.
        lines = (line.decode('utf-8', errors='replace') for i in sorted(files, reverse=True)
                 for line in archive.extractfile(files[i]))
        version, rows, prior = session(lines, fps)
        sample_lines = (line.decode('utf-8', errors='replace')
                        for i in sorted(sample_files, reverse=True)
                        for line in archive.extractfile(sample_files[i]))
        samples = _samples(sample_lines)
        _scheduler(prior, samples)
        _scheduler(rows, samples)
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


def load_google24(path):
    """Read one checked Google24 result with its compact-block workload."""
    with open(path, newline='') as f:
        rows = list(csv.DictReader(f))
    if len(rows) != 1:
        raise ValueError(f'{path}: expected one Google24 result')
    try:
        check_google24(rows[0])
        row = {k: float(v) for k, v in rows[0].items()}
        required = ('target', 'ticks', 'fresh', 'writes', 'holds', 'fresh_fps', 'kib_s',
                    'kib_write', 'psnr', 'pixels', 'settled', 'blocks')
        optional = ('plan', 'pack', 'index', 'stage_mean', 'stage_p95')
        if (any(k not in row or not math.isfinite(row[k]) for k in required) or
                any(k in row for k in optional) != all(k in row for k in optional) or
                any(k in row and (not math.isfinite(row[k]) or row[k] <= 0) for k in optional) or
                row['target'] != 24 or row['ticks'] <= 0 or
                not 0 < row['fresh'] <= row['ticks'] or not 0 < row['writes'] <= row['ticks'] or
                row['holds'] < 0 or not 0 < row['fresh_fps'] <= 24 or
                not 0 < row['kib_write'] <= 675 or row['kib_s'] <= 0 or
                row['psnr'] < 32 or row['pixels'] != 1 or row['settled'] != 1 or
                not 0 < row['blocks'] <= 86400 or
                ('rgb_pct' in row and not 0 <= row['rgb_pct'] <= 100)):
            raise ValueError
    except (TypeError, ValueError, KeyError):
        raise ValueError(f'{path}: invalid Google24 result') from None
    return row


def _weighted(rows, field):
    writes = sum(r.writes for r in rows)
    return sum(getattr(r, field)*r.writes for r in rows)/writes


def hardware_cost(rows, blocks):
    """Interpolate stage costs over the car's observed load centroids."""
    points = []
    for scene in SCENES:
        part = [r for r in rows if r.scene == scene]
        if part:
            point = {k: _weighted(part, k) for k in
                     ('plan', 'mark', 'shift', 'pack', 'index', 'upload', 'flush')}
            point['blocks'] = sum(r.blocks for r in part)/sum(r.writes for r in part)
            point['scene'] = scene
            points.append(point)
    if not points:
        raise ValueError('no hardware calibration loads')
    points.sort(key=lambda p: p['blocks'])
    left = max((p for p in points if p['blocks'] <= blocks),
               key=lambda p: p['blocks'], default=points[0])
    right = min((p for p in points if p['blocks'] >= blocks),
                key=lambda p: p['blocks'], default=points[-1])
    weight = (0 if left is right else
              max(0, min(1, (blocks-left['blocks'])/(right['blocks']-left['blocks']))))
    costs = {k: left[k]*(1-weight) + right[k]*weight for k in
             ('plan', 'mark', 'shift', 'pack', 'index', 'upload', 'flush')}
    costs['low_scene'], costs['high_scene'] = left['scene'], right['scene']
    costs['low_blocks'], costs['high_blocks'] = left['blocks'], right['blocks']
    costs['clamped'] = blocks < points[0]['blocks'] or blocks > points[-1]['blocks']
    return costs


STAGES = ('plan', 'mark', 'shift', 'pack', 'index', 'upload', 'flush')


def _features(row):
    """Describe work and scheduler pressure without tying it to a scene band."""
    blocks = row.blocks/row.writes
    return (math.log1p(blocks), row.rgb/max(1, row.blocks),
            max(0, row.writes/max(1, row.frames)-1),
            row.queue_ms/max(1, row.sample_ms))


def _weighted_neighbours(rows, target, fields=(0, 1, 2, 3)):
    """Find nearby measured windows using robustly scaled workload dimensions."""
    vectors = [_features(row) for row in rows]
    scales = []
    for field in range(4):
        values = [v[field] for v in vectors]
        middle = statistics.median(values)
        spread = statistics.median(abs(v-middle) for v in values)
        scale = max(spread*1.4826, .08 if field == 0 else .02)
        # Load remains the primary axis. A session often contains long
        # stationary stretches whose log-block spread would otherwise let
        # unlike light windows dominate a dense-map prediction.
        scales.append(min(scale, .35) if field == 0 else scale)
    ranked = []
    for row, vector in zip(rows, vectors):
        distance = math.sqrt(sum(((vector[field]-target[field])/scales[field])**2
                                 for field in fields))
        ranked.append((distance, row))
    local = [pair for pair, vector in zip(ranked, vectors)
             if abs(vector[0]-target[0]) <= math.log(1.25)]
    if len(local) >= 8:
        ranked = local
    count = min(len(ranked), max(8, round(math.sqrt(len(ranked))*.8)))
    ranked.sort(key=lambda pair: pair[0])
    selected = ranked[:count]
    weights = [1/(.15+distance)**2 for distance, _ in selected]
    return selected, weights


def _neighbour_mean(selected, weights, field):
    return sum(getattr(row, field)*row.writes*weight
               for (_, row), weight in zip(selected, weights))/sum(
                   row.writes*weight for (_, row), weight in zip(selected, weights))


def workload_context(rows, bench):
    """Infer fields absent from the host replay from like-load car windows."""
    refinements = max(0, bench.get('writes', 1)/max(1, bench.get('fresh', 1))-1)
    seed = (math.log1p(bench['blocks']), 0, refinements, 0)
    sampled = [r for r in rows if r.sample_ms > 0]
    selected, weights = _weighted_neighbours(sampled or rows, seed, fields=(0, 2))
    rgb = sum((row.rgb/max(1, row.blocks))*weight
              for (_, row), weight in zip(selected, weights))/sum(weights)
    queue = sum((row.queue_ms/max(1, row.sample_ms))*weight
                for (_, row), weight in zip(selected, weights))/sum(weights)
    if 'rgb_pct' in bench:
        rgb = bench['rgb_pct']/100
    return (seed[0], rgb, refinements, queue)


def calibrated_cost(rows, target):
    """Predict car stage cost from load, RGB mix, refinements and run-queue wait."""
    usable = [row for row in rows if row.sample_ms > 0]
    if len(usable) < 8:
        legacy = hardware_cost(rows, math.expm1(target[0]))
        return ({field: legacy[field] for field in STAGES}, rows)
    selected, weights = _weighted_neighbours(usable, target)
    return ({field: _neighbour_mean(selected, weights, field) for field in STAGES},
            [row for _, row in selected])


def calibration_validation(rows):
    """Validate on the newest chronological 30%, never used to fit the model."""
    usable = [row for row in rows if row.sample_ms > 0]
    split = max(8, int(len(usable)*.7))
    train, held = usable[:split], usable[split:]
    if len(held) < 4:
        return None
    errors, forecast_errors, legacy_errors, weighted = [], [], [], 0
    for row in held:
        predicted, _ = calibrated_cost(train, _features(row))
        total = sum(predicted.values())
        inferred = workload_context(train, dict(blocks=row.blocks/row.writes,
                                                writes=row.writes, fresh=row.frames))
        forecast, _ = calibrated_cost(train, inferred)
        legacy = hardware_cost(train, row.blocks/row.writes)
        old_total = sum(legacy[field] for field in STAGES)
        errors.append((abs(total-row.work), row.writes))
        forecast_errors.append((abs(sum(forecast.values())-row.work), row.writes))
        legacy_errors.append((abs(old_total-row.work), row.writes))
        weighted += row.work*row.writes
    def wape(values):
        return 100*sum(error*writes for error, writes in values)/weighted
    def mae(values):
        return sum(error*writes for error, writes in values)/sum(writes for _, writes in values)
    return dict(train=len(train), held=len(held), mae=mae(errors), wape=wape(errors),
                forecast_mae=mae(forecast_errors), forecast_wape=wape(forecast_errors),
                legacy_mae=mae(legacy_errors), legacy_wape=wape(legacy_errors))


def google24_projection(rows, bench, cap, baseline=None):
    # The car session is the baseline build. When comparing builds, anchor
    # its measured costs at the baseline workload and apply the like-for-like
    # host ratios once, avoiding a second adjustment for changed block count.
    anchor = baseline if baseline else bench
    context = workload_context(rows, anchor)
    observed_loads = [row.blocks/row.writes for row in rows]
    extrapolated = not min(observed_loads) <= anchor['blocks'] <= max(observed_loads)
    if extrapolated:
        legacy = hardware_cost(rows, anchor['blocks'])
        cost = {field: legacy[field] for field in STAGES}
        neighbours = [row for row in rows
                      if row.scene in (legacy['low_scene'], legacy['high_scene'])]
    else:
        cost, neighbours = calibrated_cost(rows, context)
    scales = {k: 1 for k in ('plan', 'pack', 'index')}
    if baseline:
        for key in scales:
            scales[key] = bench[key]/baseline[key]
    projected = {k: cost[k]*scales.get(k, 1) for k in STAGES}
    projected['other'] = sum(projected[k] for k in ('mark', 'shift', 'upload', 'flush'))
    projected['total'] = sum(projected[k] for k in ('plan', 'pack', 'index', 'other'))
    deadline = 1000/bench['target']
    map_budget = cap*.9/bench['target']
    band = sorted(r.work for r in neighbours)
    p50 = statistics.median(band)
    p95 = band[min(len(band)-1, math.ceil(.95*len(band))-1)]
    observed = sorted(r.blocks/r.writes for r in neighbours)
    print('Google24 hardware-cost sensitivity from the latest car session')
    print(f"benchmark: {bench['blocks']:.0f} blocks/write, {bench['kib_write']:.1f} KiB/write, "
          f"host replay {bench['fresh_fps']:.2f} fresh updates/s")
    if baseline:
        print(f"baseline benchmark workload: {baseline['blocks']:.0f} blocks/write")
    print(f"calibrated car context: RGB {100*context[1]:.1f}%, refinements "
          f"{100*context[2]:.1f}%, main-thread run-queue wait {100*context[3]:.1f}%")
    if sum(row.sample_ms > 0 for row in rows) < 8:
        print('Insufficient scheduler coverage. Using the block curve without queue adjustment.')
    if extrapolated:
        print('calibration mode: blocks-only boundary because the benchmark exceeds the '
              'observed car workload')
    print(f'observed neighbours: {len(neighbours)} windows, '
          f'{observed[0]:.0f}–{observed[-1]:.0f} blocks/write')
    if baseline:
        print('host relative stage cost: ' + ', '.join(
            f'{k} {100*(scales[k]-1):+.1f}%' for k in ('plan', 'pack', 'index')))
        print(f"host total stage evidence: mean {baseline['stage_mean']:.2f}→{bench['stage_mean']:.2f} ms, "
              f"p95 {baseline['stage_p95']:.2f}→{bench['stage_p95']:.2f} ms")
    print(f"projected car stages: plan {projected['plan']:.2f} ms, pack {projected['pack']:.2f} ms, "
          f"index {projected['index']:.2f} ms, other {projected['other']:.2f} ms, "
          f"total {projected['total']:.2f} ms")
    print(f"24 fps deadline: {deadline:.2f} ms, stage headroom {deadline-projected['total']:+.2f} ms, "
          f"stage-only capacity {1000/projected['total']:.2f} updates/s")
    print(f'car-window stage spread in bracket ({len(band)} windows): median {p50:.2f} ms, p95 {p95:.2f} ms')
    validation = calibration_validation(rows)
    if validation:
        print(f"time-held-out validation: first {validation['train']} windows trained, newest "
              f"{validation['held']} held out; observed-context MAE {validation['mae']:.2f} ms "
              f"(WAPE {validation['wape']:.1f}%), inferred-context MAE "
              f"{validation['forecast_mae']:.2f} ms (WAPE {validation['forecast_wape']:.1f}%), "
              f"blocks-only MAE "
              f"{validation['legacy_mae']:.2f} ms (WAPE {validation['legacy_wape']:.1f}%)")
    print(f"map bandwidth: {bench['kib_write']:.1f}/{map_budget:.1f} KiB per target frame, "
          f"margin {100*(1-bench['kib_write']/map_budget):+.1f}%")
    source = 'host CSV' if 'rgb_pct' in anchor else 'nearby car windows'
    print(f'Sensitivity projection only. RGB source: {source}. Scheduler pressure is inferred '
          'from car samples when available. The model does not predict scanout, '
          'per-frame latency and does not predict displayed FPS.')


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
    modes.add_argument('--google24', metavar='CURRENT_GOOGLE24_CSV',
                       help='project Google24 workload through observed car stage costs')
    parser.add_argument('--google24-baseline', metavar='BASELINE_GOOGLE24_CSV',
                        help='scale observed stage costs by current/baseline host timing')
    args = parser.parse_args()
    try:
        if args.google24_baseline and not args.google24:
            raise ValueError('--google24-baseline requires --google24')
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
        if args.google24:
            if cap != 5500 or args.fps != 24:
                raise ValueError('Google24 projection needs a 24 FPS, 5500 KiB/s car session')
            current = load_google24(args.google24)
            baseline = load_google24(args.google24_baseline) if args.google24_baseline else None
            if baseline and not all(k in current and k in baseline for k in
                                    ('plan', 'pack', 'index', 'stage_mean', 'stage_p95')):
                raise ValueError('Google24 relative projection needs host timing fields in both CSVs')
            google24_projection(rows, current, cap, baseline)
    except (ValueError, TypeError, OSError, KeyError, csv.Error, tarfile.TarError, ZeroDivisionError) as exc:
        parser.error(str(exc))


if __name__ == '__main__':
    main()
