#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Read renderer windows and scheduler measurements from a WOC archive."""
import argparse
import csv
import re
import sys
import tarfile
from dataclasses import dataclass
from datetime import datetime, timezone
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
CPU = re.compile(
    r'cpu layer (\d+): main us/write plan (\d+) prepare (\d+) pack (\d+) index (\d+) upload (\d+) flush (\d+)')
PLANNER = re.compile(r'planner layer (\d+): (\d+) plans (\d+) idle')
RD = re.compile(r'map RD layer (\d+) profile (\d+) plans (\d+)')
CYCLE = re.compile(
    r'cycle layer (\d+): (\d+) fresh us total (\d+) image (\d+) timer (\d+) '
    r'ready (\d+) work (\d+) diag (\d+) cpu (\d+) queue (\d+) sync (\d+) gaps (\d+)')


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
    cycle_fresh: int = 0
    cycle_total_us: int = 0
    cycle_image_us: int = 0
    cycle_timer_us: int = 0
    cycle_ready_us: int = 0
    cycle_work_us: int = 0
    cycle_diag_us: int = 0
    cycle_cpu_us: int = 0
    cycle_queue_us: int = 0
    cycle_sync_us: int = 0
    cycle_gaps: int = 0
    stage_cpu: tuple = ()
    plans: int = 0
    idle: int = 0
    rd_plans: int = 0

    @property
    def scene(self):
        return SCENES[sum(self.blocks >= n*self.writes for n in (5000, 14000, 26000, 40000))]


def session(lines, fps):
    """The clock can reset at boot. Use rotation order and the last start marker."""
    pending, rows, version, pid = {}, [], None, 0
    chroma, regions, cycles, completed = {}, {}, {}, {}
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
            cycles.clear()
            completed.clear()
            rows = []
        m = MAP.search(line)
        if m:
            layer, target, frames, payload, holds, ms, age, *counts = m.groups()
            pending.pop(layer, None)
            chroma.pop(layer, None)
            regions.pop(layer, None)
            cycles.pop(layer, None)
            completed.pop(layer, None)
            if int(target) == fps and int(ms):
                flat, two, luma, rgb, tail = map(int, counts)
                ended = datetime.fromisoformat(line[:23]).replace(tzinfo=timezone.utc).timestamp()
                pending[layer] = (ended, int(frames), int(payload), int(holds), int(ms),
                                  float(age), flat+two+luma+rgb, rgb, tail, int(layer), pid)
        # CPU, RD and planner detail follow the native summary. Never
        # associate them with a different layer or an earlier window.
        for pattern in (CPU, PLANNER, RD):
            detail = pattern.search(line)
            if detail and detail[1] in completed:
                row = completed[detail[1]]
                if pattern is CPU:
                    row.stage_cpu = tuple(map(int, detail.groups()[1:]))
                elif pattern is PLANNER:
                    row.plans, row.idle = int(detail[2]), int(detail[3])
                elif detail[2] == '1':
                    row.rd_plans = int(detail[3])
        c = CHROMA.search(line)
        if c and c[1] in pending:
            chroma[c[1]] = (int(c[2]), int(c[3]))
        r = REGIONS.search(line)
        if r and r[1] in pending:
            regions[r[1]] = (int(r[2]), int(r[3]), int(r[4]))
        c = CYCLE.search(line)
        if c:
            layer, *values = c.groups()
            values = tuple(map(int, values))
            if layer in pending:
                cycles[layer] = values
            elif layer in completed:
                _set_cycle(completed[layer], values)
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
                        # 0.9.140's compact one-bin diagnostic repeatedly
                        # accumulated t8 into the same bucket. It did not
                        # affect rendering, but makes uv8 unusable even when
                        # the printed value happens to be below samples.
                        if version == '0.9.140':
                            window.uv8 = -1
                    if layer in cycles:
                        _set_cycle(window, cycles.pop(layer))
                    completed[layer] = window
                    rows.append(window)
    if not rows:
        raise ValueError('no matched native map windows in the latest session at this fps')
    return version, rows, prior


def _set_cycle(row, values):
    if not values[0] or values[1] != sum(values[2:7]):
        return
    (row.cycle_fresh, row.cycle_total_us, row.cycle_image_us,
     row.cycle_timer_us, row.cycle_ready_us, row.cycle_work_us,
     row.cycle_diag_us, row.cycle_cpu_us, row.cycle_queue_us,
     row.cycle_sync_us, row.cycle_gaps) = values


def _fresh_timing(row, calibration_fps):
    """Return cycle, non-stage time, and non-timer residual in milliseconds."""
    measured_stage = row.work*row.writes/max(1, row.frames)
    if row.cycle_fresh and not row.cycle_gaps:
        cycle = row.cycle_total_us/1000/row.cycle_fresh
        timer = row.cycle_timer_us/1000/row.cycle_fresh
        outside = max(0, cycle-measured_stage)
        return cycle, outside, max(0, cycle-timer-measured_stage)
    cycle = row.ms/max(1, row.frames)
    outside = max(0, cycle-measured_stage)
    # Legacy windows do not separate deliberate timer sleep. Retain only
    # elapsed time beyond both the configured cadence and measured work.
    excess = max(0, cycle-max(1000/calibration_fps, measured_stage))
    return cycle, outside, excess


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
        # A long-lived renderer can outlive every rotated start line. Infer
        # its one PID from scheduler samples overlapping this map window.
        if not row.pid:
            candidates = {sample[2] for sample in samples
                          if row.ended-row.ms/1000 < sample[0] <= row.ended}
            if len(candidates) == 1:
                row.pid = candidates.pop()
        prior = previous.get((row.pid, row.layer), 0)
        start = prior if 0 < row.ended-prior < 7 else row.ended-row.ms/1000
        matched = [s for s in samples if s[2] == row.pid and start < s[0] <= row.ended]
        row.sample_ms = sum(s[1] for s in matched)
        row.cpu_ms = sum(s[3] for s in matched)
        row.queue_ms = sum(s[4] for s in matched)
        previous[row.pid, row.layer] = row.ended


def _latest_drive(rows, gap_seconds=300):
    """Keep the newest contiguous drive, leaving older activity as history."""
    if not rows:
        return rows, []
    split = 0
    for index, (left, right) in enumerate(zip(rows, rows[1:]), 1):
        if right.ended-left.ended > gap_seconds:
            split = index
    return rows[split:], rows[:split]


def read_archive(path, fps):
    with tarfile.open(path, 'r:gz') as archive:
        files, sample_files = {}, {}
        cap = deployed_version = None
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
            if name == 'deploy.txt':
                deployed = archive.extractfile(member).read().decode('utf-8', errors='replace')
                match = re.search(r'^\s*tool cluster-render (\S+)', deployed, re.MULTILINE)
                if match:
                    deployed_version = match[1]
        # Read renderer and scheduler samples in memory. Keep private logs out of the tree.
        lines = (line.decode('utf-8', errors='replace') for i in sorted(files, reverse=True)
                 for line in archive.extractfile(files[i]))
        version, rows, prior = session(lines, fps)
        version = version or deployed_version
        # Some retained logs predate the start marker but deploy.txt still
        # identifies the affected build. Invalidate its broken one-bin t8
        # diagnostic across both the selected drive and history.
        if version == '0.9.140':
            for row in rows + prior:
                row.uv8 = -1
        sample_lines = (line.decode('utf-8', errors='replace')
                        for i in sorted(sample_files, reverse=True)
                        for line in archive.extractfile(sample_files[i]))
        samples = _samples(sample_lines)
        _scheduler(rows, samples)
        rows, parked = _latest_drive(rows)
        prior.extend(parked)
        _scheduler(prior, samples)
        return version, cap, rows, prior


def summary(rows):
    frames = sum(r.frames for r in rows)
    writes = sum(r.writes for r in rows)
    blocks = sum(r.blocks for r in rows)

    def percent(field):
        valid = [r for r in rows if getattr(r, field) >= 0]
        denominator = sum(r.samples for r in valid)
        return (100*sum(getattr(r, field) for r in valid)/denominator
                if denominator else float('nan'))

    return dict(uv8=percent('uv8'), flat=percent('flat'), le8=percent('le8'),
                fps=1000*frames/sum(r.ms for r in rows), frames=frames, writes=writes,
                holds=sum(r.holds for r in rows), kib=sum(r.payload for r in rows)/1024/writes,
                blocks=blocks/writes, rgb=100*sum(r.rgb for r in rows)/max(1, blocks),
                tail=100*sum(r.tail for r in rows)/max(1, blocks),
                age=sum(r.age*r.frames for r in rows)/max(1, frames),
                work=sum(r.work*r.writes for r in rows)/writes)


PRESSURES = ('normal', 'moderate', 'severe')


def pressure(row):
    """Use the renderer controller's run-queue bands, in milliseconds/s."""
    wait = 1000*row.queue_ms/max(1, row.sample_ms)
    return PRESSURES[2 if wait >= 600 else 1 if wait >= 350 else 0]


def empirical_distribution(rows, calibration_fps=20):
    """Aggregate the measured joint workload/pressure distribution."""
    usable = [row for row in rows if row.sample_ms > 0 and row.frames]
    if not usable:
        raise ValueError('no scheduler samples for an empirical distribution')
    duration = sum(row.ms for row in usable)
    result = []
    for scene in SCENES:
        for band in PRESSURES:
            part = [row for row in usable if row.scene == scene and pressure(row) == band]
            if not part:
                continue
            writes = sum(row.writes for row in part)
            frames = sum(row.frames for row in part)
            blocks = sum(row.blocks for row in part)
            stage = sum(row.work*row.writes for row in part)
            timings = [_fresh_timing(row, calibration_fps) for row in part]
            outside = sum(timing[1]*row.frames
                          for timing, row in zip(timings, part))
            result.append(dict(
                scene=scene, pressure=band, windows=len(part),
                duration_pct=100*sum(row.ms for row in part)/duration,
                blocks=blocks/writes,
                queue_ms_s=sum(1000*row.queue_ms/max(1, row.sample_ms)*row.ms
                               for row in part)/sum(row.ms for row in part),
                rgb_pct=100*sum(row.rgb for row in part)/max(1, blocks),
                refinements_pct=100*max(0, writes-frames)/max(1, frames),
                stage_ms=stage/writes,
                stage_fresh_ms=stage/frames,
                cycle_ms=sum(timing[0]*row.frames
                             for timing, row in zip(timings, part))/frames,
                outside_ms=outside/frames))
    return result


def print_empirical(rows, calibration_fps=20):
    """Emit an anonymous aggregate profile reusable by host simulations."""
    fields = ('scene', 'pressure', 'windows', 'duration_pct', 'blocks',
              'queue_ms_s', 'rgb_pct', 'refinements_pct', 'stage_ms',
              'stage_fresh_ms', 'cycle_ms', 'outside_ms')
    writer = csv.DictWriter(sys.stdout, fieldnames=fields)
    writer.writeheader()
    for cell in empirical_distribution(rows, calibration_fps):
        writer.writerow({key: (f'{value:.3f}' if isinstance(value, float) else value)
                         for key, value in cell.items()})


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('archive')
    parser.add_argument('--fps', type=int, default=24)
    modes = parser.add_mutually_exclusive_group()
    modes.add_argument('--sequence', nargs=2, type=int, metavar=('START', 'COUNT'),
                       help='export zero-based window range as profile and duration in ms')
    modes.add_argument('--empirical', action='store_true',
                       help='export anonymous joint workload/run-queue calibration cells as CSV')
    args = parser.parse_args()
    try:
        version, cap, rows, _ = read_archive(args.archive, args.fps)
        if args.empirical:
            print_empirical(rows, args.fps)
            return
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
        complete = [row for row in rows if row.cycle_fresh and not row.cycle_gaps]
        if complete:
            fresh = sum(row.cycle_fresh for row in complete)
            def mean_ms(key):
                return sum(getattr(row, 'cycle_' + key + '_us') for row in complete)/1000/fresh
            parts = ('total', 'image', 'timer', 'ready', 'work', 'diag', 'cpu', 'queue', 'sync')
            print(f'{fresh} complete intervals, ms/fresh (cpu, queue and sync overlap): ' +
                  ' '.join(f'{key}={mean_ms(key):.2f}' for key in parts))
    except (ValueError, TypeError, OSError, KeyError, csv.Error, tarfile.TarError, ZeroDivisionError) as exc:
        parser.error(str(exc))


if __name__ == '__main__':
    main()
