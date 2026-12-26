#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Replay Google24 with measured scheduler pressure from a native RD drive."""
from concurrent.futures import ThreadPoolExecutor
import csv
from dataclasses import dataclass
import io
import json
from pathlib import Path
from statistics import linear_regression, mean, median
import tarfile
from tempfile import TemporaryDirectory

import map_cvvdp
import map_lab as lab
import map_trace

PERIOD = 1e6 / 24
FIELDS = ('plan', 'pack', 'index')


def active(row):
    # A still picture can generate many idle decisions and expensive exact
    # refreshes. Neither measures sustained motion encoder throughput.
    return (row.writes > 0 and row.rd_plans == row.plans == row.writes == row.frames
            and not row.idle and not row.holds and row.cycle_cpu_us > 0
            and row.cycle_fresh > 0 and not row.cycle_gaps
            and len(row.stage_cpu) == 6 and min(row.stage_cpu) > 0)


def pressure(r):
    return r.cycle_queue_us / r.cycle_cpu_us


def affine(x, y):
    slope, fixed = linear_regression(x, y)
    if slope < 0:
        return mean(y), 0.
    if fixed < 0:
        return 0., sum(i*j for i, j in zip(x, y))/sum(i*i for i in x)
    return fixed, slope


@dataclass
class Model:
    cpu: list
    wall: tuple
    interval: tuple
    byte_io: bool = False

    def costs(self, queue, scale):
        # CPU is thread time, measured per successful write. Apply the
        # scheduler stretch once to the scaled CPU path, never to wire time.
        stretch = self.wall[0] + queue*self.wall[1]
        plan, prepare, pack, index, upload, flush = self.cpu
        values = []
        for i in range(2):
            values.append(stretch * plan[i]*scale['plan'])
        for i in range(2):
            values.append(stretch * (prepare[i] + pack[i]*scale['pack'] +
                                      index[i]*scale['index'] +
                                      (0 if self.byte_io and i else upload[i] + flush[i])))
        return values

    def io_cost(self, queue):
        return (self.wall[0] + queue*self.wall[1]) * (self.cpu[4][1] + self.cpu[5][1])

    def estimate(self, row, scale=None):
        fixed, slope, rf, rs = self.costs(pressure(row), scale or dict.fromkeys(FIELDS, 1))
        stage = fixed + rf + (slope + rs)*row.blocks/row.writes
        if self.byte_io:
            stage += self.io_cost(pressure(row))*row.payload/row.writes
        period = max(PERIOD, self.interval[0]+self.interval[1]*stage)
        return stage, 1e6/period


def fit(rows, byte_io=False):
    x = [r.blocks/r.writes for r in rows]
    cpu = [affine(x, list(values)) for values in zip(*(r.stage_cpu for r in rows))]
    if byte_io:
        payload = [r.payload/r.writes for r in rows]
        for stage in (4, 5):
            cpu[stage] = affine(payload, [r.stage_cpu[stage] for r in rows])
    wall = affine([pressure(r) for r in rows],
                  [r.work*1000/sum(r.stage_cpu) for r in rows])
    # A separate field forecast includes source availability, timer jitter
    # and dispatch. These cannot be identified from stage time alone.
    interval = affine([r.work*1000 for r in rows], [r.ms*1000/r.frames for r in rows])
    return Model(cpu, wall, interval, byte_io)


def validation(rows, byte_io=False):
    # Withhold contiguous groups, including their stage and cadence data.
    # Scheduler pressure and input complexity remain explanatory variables.
    predictions = []
    for fold in range(5):
        a, b = len(rows)*fold//5, len(rows)*(fold+1)//5
        model = fit(rows[:a]+rows[b:], byte_io)
        for r in rows[a:b]:
            stage, fps = model.estimate(r)
            predictions.append((r, stage/1000, 1000*r.frames/r.ms, fps))
    result = metrics(predictions)
    result['by_pressure'] = {}
    for band in map_trace.PRESSURES:
        group = [p for p in predictions if map_trace.pressure(p[0]) == band]
        if group:
            result['by_pressure'][band] = metrics(group)
    return result


def metrics(predictions):
    rows = [p[0] for p in predictions]
    return dict(windows=len(rows), stage_mae_ms=mean(abs(r.work-b) for r,b,_,_ in predictions),
                fps_mae=mean(abs(a-b) for _,_,a,b in predictions),
                observed_fps=1000*sum(r.frames for r in rows)/sum(r.ms for r in rows),
                predicted_fps=weighted_fps((r, fps) for r, _, _, fps in predictions))


def weighted_fps(pairs):
    # Match the observed frames / elapsed time statistic, including partial windows.
    frames, seconds = 0, 0.
    for row, fps in pairs:
        frames += row.frames
        seconds += row.frames/fps
    return frames/seconds


def sequences(rows):
    # Keep adjacent five-second windows together. Select the median and
    # maximum mean pressure independently of video quality and throughput.
    duration = 487*PERIOD/1000
    runs = []
    for start in range(len(rows)):
        segment = []
        for row in rows[start:]:
            if segment and (row.layer != segment[-1].layer or row.pid != segment[-1].pid or
                            abs(row.ended-segment[-1].ended-row.ms/1000) > 1):
                break
            segment.append(row)
            if sum(r.ms for r in segment) >= duration:
                def at(i):
                    t = i*PERIOD/1000
                    for r in segment:
                        if t < r.ms:
                            return pressure(r)
                        t -= r.ms
                    raise ValueError('short pressure trace')
                runs.append([at(i) for i in range(487)])
                break
    if not runs:
        raise ValueError('need a continuous 487-tick active trace')
    return sorted(runs, key=mean)


def write_curve(path, model, schedule, scale, dispatch=0, stretch=None):
    if len(schedule) != 487:
        raise ValueError('need one pressure sample per source tick')
    if not model.byte_io:
        raise ValueError('field replay requires byte-based upload costs')
    with path.open('w') as out:
        print('QUEUE2', file=out)
        if stretch is None:
            stretch = [1.] * len(schedule)
        if len(stretch) != len(schedule) or not all(v > 0 for v in stretch):
            raise ValueError('expected one positive stretch per tick')
        for q, factor in zip(schedule, stretch):
            print(*(v*factor for v in model.costs(q, scale)), dispatch, model.io_cost(q)*factor, file=out)


def read(path):
    with path.open() as f:
        return list(csv.DictReader(f))


# Three interleaved Google24 runs per build. Median plan, pack and index
# milliseconds for 0.9.3 divided by the renderer in the pinned car log.
# These measured factors link the current reference to the original drive.
REFERENCE = dict(plan=0.6510/1.1136, pack=0.6366/0.9541, index=1.7760/1.7623)


def scales_for(folder, paired, baseline=REFERENCE, index_only=False):
    def timing(label):
        rows = []
        for i in range(1, 4):
            row, = read(folder/f'{label}-{i}.csv')
            lab.check(row)
            if int(row['rd_plans']) != 487:
                raise ValueError('expected native RD on every tick')
            rows.append(row)
        return {k: median(float(r[k]) for r in rows) for k in FIELDS}

    candidate = timing('new')
    if not paired:
        return dict(new=baseline)
    base = timing('reference')
    stages = ('index',) if index_only else FIELDS
    return dict(reference=baseline,
                new={**baseline, **{k: baseline[k]*(candidate[k]/base[k]) for k in stages}})


def burst_factors(rows, cpu, byte_io=False):
    # Use the busiest continuous sequence of fresh writes by tile count.
    # The ring contains only the end of the drive. Its short-time variation
    # is a sensitivity test, separate from the full-drive calibration.
    current = []
    best = None
    for row in rows:
        if current and (row['sequence'] != current[-1]['sequence'] + 1 or
                        row['layer'] != current[-1]['layer'] or
                        not 0 < row['done_us']-current[-1]['done_us'] < 1e6):
            current = []
        if not row['fresh']:
            current = []
            continue
        current.append(row)
        if len(current) == 487:
            total = sum(r['tiles'] for r in current)
            if best is None or total > best[0]:
                best = total, current[:]
            current.pop(0)
    if best is None:
        raise ValueError('no continuous fresh frame history')
    # Divide out the predicted cost of the logged content, then normalize
    # each ~5 s block to mean one so we do not charge slow windows twice.
    def predicted(r):
        return sum(a+b*r['bytes' if byte_io and i >= 4 else 'tiles']
                   for i, (a, b) in enumerate(cpu))
    residual = [(r['stage_us']+r['flush_us'])/predicted(r) for r in best[1]]
    factors = []
    for start in range(0, 487, 122):
        group = residual[start:start+122]
        avg = mean(group)
        factors.extend(v/avg for v in group)
    return best[1][0]['sequence'], factors


def archive_bursts(archive, info):
    with tarfile.open(archive) as data:
        member, = [m for m in data if m.name.endswith('/run-cluster-render-map-frames.csv')]
        with io.TextIOWrapper(data.extractfile(member)) as f:
            rows = [{k: int(v) for k, v in r.items()} for r in csv.DictReader(f)]
    if 'burst_layer' in info and {r['layer'] for r in rows} != {info['burst_layer']}:
        raise ValueError('unexpected layer in burst sensitivity trace')
    return burst_factors(rows, info['model']['cpu'], info['model'].get('byte_io', False))


def bursts(archive, out, clip, builds):
    info = json.loads((out/'calibration.json').read_text())
    if info['archive_sha256'] != lab.digest(archive) or lab.digest(clip) != lab.GOOGLE24:
        raise ValueError('inputs do not match calibration')
    start, factors = archive_bursts(archive, info)
    print('Within-window sensitivity from sequence', start)
    for name, binary in builds.items():
        if info['bins'][name] != lab.digest(binary):
            raise ValueError('binary changed since calibration')
        lines = (out/f'{name}-nominal.curve').read_text().splitlines()
        curve = out/f'{name}-bursts.curve'
        with curve.open('w') as f:
            print(lines[0], file=f)
            for factor, line in zip(factors, lines[1:]):
                print(*(float(v)*factor if i != 4 else 0 for i, v in enumerate(line.split())), file=f)
        result = lab.run(binary, clip, out/f'{name}-bursts.csv', False, 0, curve, rd=1)
        if result['pixels'] != '1' or result['settled'] != '1':
            raise ValueError('reconstruction failed under burst load')
        print(name, *(result[k] for k in ('fresh_fps', 'fresh', 'replaced', 'model_p99_ms')))


def verify_rgb(binary, clip, out):
    # Pinned full-panel 0.9.3 reference and reconstructed RGB
    # at 24 Hz. Compare the entire sequence, including the order of frames.
    expected = dict(rgb_sha256='14d7dc5478c00b4de4279113b7877b36bdbadaa612a2829df10da51a1281fe86',
                    reference_sha256='ea1d2905a44e34645c14b8d728ae551cf752a58e72befbecd3a4371707c0801e')
    with TemporaryDirectory(dir=out) as tmp:
        prefix = Path(tmp)/'new'
        result = map_cvvdp.capture(binary, out/'new-nominal.curve', clip,
                                   prefix, (0, 0, 1920, 720), (0, 487))
        result['reference_sha256'] = lab.digest(prefix.with_suffix('.ref.rgb'))
        result['identical'] = all(result[k] == v for k, v in expected.items())
        (out/'rgb.json').write_text(json.dumps(result, indent=2)+'\n')
        if not result['identical']:
            raise ValueError('RGB changed vs 0.9.3, rerun ColorVideoVDP')


def evaluate(archive, out, clip, builds, field, index_only=False):
    if lab.digest(clip) != lab.GOOGLE24:
        raise ValueError('wrong video')
    model, runs, info, rows = field
    info['paired'] = 'reference' in builds
    info['index_only'] = index_only
    scales = scales_for(out, info['paired'], info.get('baseline', REFERENCE), index_only)
    info['scale'] = scales
    info['field_fps'] = {k: weighted_fps((r, model.estimate(r, scale)[1]) for r in rows)
                         for k, scale in scales.items()}
    info['archive_sha256'] = lab.digest(archive)
    info['bins'] = {k: lab.digest(v) for k, v in builds.items()}
    nominal = runs[len(runs)//2]
    cases = []
    for name, scale in scales.items():
        for label, schedule in [('nominal', nominal), ('peak', runs[-1])]:
            cases.append((name, label, scale, schedule))
    # Halve only the projected index gain for an index-only experiment.
    # Otherwise simulate a starved worker in both shared stages.
    partial = dict(scales['new'])
    for key in (('index',) if index_only else ('plan', 'pack')):
        partial[key] = (partial[key]+1)/2
    cases.append(('new', 'half', partial, nominal))
    # Stress the scheduling boundary with the 95th percentile of the
    # observed mean ready-to-work plus diagnostic time, every frame.
    extra = sorted((r.cycle_ready_us+r.cycle_diag_us)/r.cycle_fresh for r in rows)
    info['dispatch_us'] = extra[(95*len(extra)-1)//100]
    cases.append(('new', 'dispatch', scales['new'], nominal))
    complexity = lab.read_complexity(Path('tools/google24_complexity.csv'))

    def replay(case):
        name, label, scale, schedule = case
        path = out/f'{name}-{label}'
        curve = path.with_suffix('.curve')
        write_curve(curve, model, schedule, scale, info['dispatch_us'] if label == 'dispatch' else 0)
        result = lab.run(builds[name], clip, path.with_suffix('.csv'), False, 0, curve, rd=1)
        ticks = lab.delivered_ticks(path.with_suffix('.ticks'))
        hard = lab.write_perceptual(path.with_suffix('.quality.csv'), ticks, complexity)
        if result['pixels'] != '1' or result['settled'] != '1':
            raise ValueError(f'{path}: reconstruction failed')
        return dict(profile=name, pressure=label, mean_queue=mean(schedule),
                    min_hard_ssim=min(r['ssim'] for r in hard),
                    incomplete_sets=sum(r['frames'] != r['delivered'] for r in hard), **result)

    with ThreadPoolExecutor(max_workers=4) as pool:
        results = list(pool.map(replay, cases))
    with (out/'results.csv').open('w', newline='') as f:
        writer = csv.DictWriter(f, fieldnames=results[0].keys())
        writer.writeheader()
        writer.writerows(results)
    ticks = lab.delivered_ticks(out/'new-nominal.ticks')
    info['extrapolated_ticks'] = sum(r['blocks'] > info['max_blocks'] for r in ticks)
    if model.byte_io:
        info['extrapolated_payload_ticks'] = sum(r['bytes'] > info['max_payload'] for r in ticks)
    (out/'calibration.json').write_text(json.dumps(info, indent=2)+'\n')
    for r in results:
        print(*(r[k] for k in ('profile', 'pressure', 'fresh_fps', 'fresh', 'replaced',
                               'ssim', 'min_hard_ssim', 'model_p95_ms', 'model_p99_ms')), flush=True)
    loop, = [r for r in results if r['profile'] == 'new' and r['pressure'] == 'nominal']
    problems = lab.issues(read(out/'new-1.csv')[0], loop)
    if int(loop['holds']) or loop['incomplete_sets'] or not loop['min_hard_ssim'] >= .97:
        problems.append('hard windows or holds')
    if problems:
        raise ValueError(', '.join(problems))
    verify_rgb(builds['new'], clip, out)
    print('PASS Google24 nominal, full RGB matches 0.9.3')
