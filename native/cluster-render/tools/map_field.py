#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Profile Google24 against a pinned field drive with a shared-slot producer."""
import argparse
from datetime import datetime
import json
import os
from pathlib import Path
import re
from statistics import mean
import tarfile

import map_lab as lab
import map_queue as mq
import map_trace

# The renderer ring lost the beginning of this drive. Recover that part
# from the matching journal only, and check alignment against the ring.
DRIVE = '4f790cf5aa02df1bb9e591b732a8152e8395552e0c6968c1dcf14203aae7e80e'
MINIMAL_DRIVE = '8ab3a8eae33292b2041bafefb82d408f6b55ba1a70cbb41f781ee33806c40d78'
DASHBOARD_DRIVE = '8669c38adc3f525ecd2a9cd19fc04f9608c37bc8f6efa2c84bb9b4e14c258d0d'


def calibrate(path, *, stepped=False):
    digest = lab.digest(path)
    if stepped and digest == MINIMAL_DRIVE:
        # Layer 584 ran at 24 Hz. The later layer 596 runs at 20 Hz and
        # must not contribute cadence, CPU costs or pressure samples.
        version, cap, rows, _ = map_trace.read_archive(path, 24)
        active = [r for r in rows if mq.active(r)]
        if ((version, cap, len(rows), len(active)) != ('0.11.1', 5500, 22, 17)
                or {r.layer for r in rows} != {584}):
            raise ValueError('inconsistent minimalist capture')
        return profile(version, rows, active, baseline=dict.fromkeys(mq.FIELDS, 1.),
                       layer=584, burst_layer=596, burst_source_fps=20)
    if digest == DASHBOARD_DRIVE:
        version, cap, rows, _ = map_trace.read_archive(path, 24)
        active = [r for r in rows if mq.active(r)]
        if (version, cap, len(rows), len(active)) != ('0.10.153', 5500, 325, 308):
            raise ValueError('inconsistent dashboard capture')
        # This drive already includes the shared-slot planner and packer.
        return profile(version, rows, active, baseline=dict.fromkeys(mq.FIELDS, 1.))
    if digest != DRIVE:
        raise ValueError('expected 20261219T185118Z or 20261220T143255Z field archive')
    version, cap, tail, _ = map_trace.read_archive(path, 24)
    with tarfile.open(path) as data:
        logs = {Path(m.name).name: m for m in data if m.isfile()}
        lines = [line.decode(errors='replace').rstrip()
                 for suffix in ('.3', '.2', '.1', '')
                 for line in data.extractfile(logs['kept-journal.log'+suffix])
                 if b'cluster-render[13821]' in line]
    rows = [r for r in map_trace.session(lines, 24)[1] if r.layer == 47]
    if (version != '0.9.146' or cap != 5500 or len(rows) != 284 or len(tail) != 221 or
            any(abs(a.ended-b.ended) > 1 or a.writes != b.writes or a.blocks != b.blocks
                for a, b in zip(rows[-len(tail):], tail))):
        raise ValueError('inconsistent journal and renderer counters')
    active = []
    plans, shared, packed, helper_rows = 0, 0, 0, 0
    def reports(kind):
        return [s for s in lines if kind+' layer 47:' in s][-len(rows):]
    for row, plan, fit, scan in zip(rows, reports('planner'), reports('pack'), reports('helpers'), strict=True):
        if not mq.active(row):
            continue
        for line in (plan, fit, scan):
            if abs(datetime.fromisoformat(line[:26]+'+00:00').timestamp()-row.ended) > 1:
                raise ValueError('misaligned helper report')
        caller, helper = map(int, re.search(r'rows (\d+)/(\d+)', scan).groups())
        fit_rows = sum(map(int, re.search(r'rows (\d+)/(\d+)', fit).groups()))
        if caller + helper != 180*row.plans or fit_rows % 180:
            raise ValueError('inconsistent helper coverage')
        active.append(row)
        if row.blocks >= 8192*row.writes:
            plans += row.plans
            shared += int(re.search(r'(\d+) parallel', plan)[1])
            packed += fit_rows//180
            helper_rows += helper
    return profile(version, rows, active, dense_plans=plans, dense_shared=shared,
                   dense_pack=packed, dense_helper_share=helper_rows/(180*plans))


def profile(version, rows, active, **details):
    model, runs = mq.fit(active, byte_io=True), mq.sequences(active)
    info = dict(version=version, windows=len(rows), active=len(active), validation=mq.validation(active, byte_io=True),
                tile_validation=mq.validation(active), max_payload=max(r.payload/r.writes for r in active),
                writes=sum(r.writes for r in active), seconds=sum(r.ms for r in active)/1000,
                model=vars(model), max_blocks=max(r.blocks/r.writes for r in active),
                mean_queue=[mean(r) for r in runs], **details)
    return model, runs, info, active


def main(archive, out, clip, new, reference=None, index_only=False):
    if lab.digest(clip) != lab.GOOGLE24:
        raise ValueError('wrong clip')
    out.mkdir(parents=True, exist_ok=True)
    field = calibrate(archive)
    info = field[2]
    print('Validation', json.dumps(info['validation']), flush=True)
    builds = dict(new=new)
    if reference:
        builds = dict(reference=reference, new=new)
    if index_only and not reference:
        raise ValueError('index-only comparison requires a reference')
    print('Paired' if reference else 'Fixed', 'calibration for', info['version'], flush=True)
    original = os.sched_getaffinity(0)
    if os.getenv('MAP_CPUS'):
        os.sched_setaffinity(0, {int(i) for i in os.environ['MAP_CPUS'].split(',')})
    try:
        for i in range(1, 4):
            for key in (list(builds) if i % 2 else list(reversed(builds))):
                r = lab.run(builds[key], clip, out/f'{key}-{i}.csv', False, 0, rd=1)
                lab.check(r)
                print(key, i, *(r[k] for k in mq.FIELDS), r['plan_parallel'], flush=True)
    finally:
        os.sched_setaffinity(0, original)
    mq.evaluate(archive, out, clip, builds, field=field, index_only=index_only)
    mq.bursts(archive, out, clip, builds)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    for arg in ('archive', 'out', 'clip', 'new'):
        parser.add_argument(arg, type=Path)
    parser.add_argument('--reference', type=Path, help='reference benchmark matching the chosen calibration')
    parser.add_argument('--index-only', action='store_true', help='keep plan and pack costs fixed')
    main(**vars(parser.parse_args()))
