#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Profile Google24 against the 0.9.2 drive with a shared-slot producer."""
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


def calibrate(path):
    if lab.digest(path) != DRIVE:
        raise ValueError('expected 0.9.2 field archive from 20261219T185118Z')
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
    model, runs = mq.fit(active, byte_io=True), mq.sequences(active)
    info = dict(version=version, windows=len(rows), active=len(active), validation=mq.validation(active, byte_io=True),
                tile_validation=mq.validation(active), max_payload=max(r.payload/r.writes for r in active),
                writes=sum(r.writes for r in active), seconds=sum(r.ms for r in active)/1000,
                model=vars(model), max_blocks=max(r.blocks/r.writes for r in active),
                mean_queue=[mean(r) for r in runs], dense_plans=plans, dense_shared=shared,
                dense_pack=packed, dense_helper_share=helper_rows/(180*plans))
    return model, runs, info, active


def main(archive, out, clip, new, reference=None):
    if lab.digest(clip) != lab.GOOGLE24:
        raise ValueError('wrong clip')
    out.mkdir(parents=True, exist_ok=True)
    field = calibrate(archive)
    info = field[2]
    print('Validation', json.dumps(info['validation']), flush=True)
    builds = dict(new=new)
    if reference:
        builds = dict(reference=reference, new=new)
    print('Paired with 0.9.3' if reference else 'Fixed 0.9.3 calibration', flush=True)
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
    mq.evaluate(archive, out, clip, builds, field=field)
    mq.bursts(archive, out, clip, builds)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    for arg in ('archive', 'out', 'clip', 'new'):
        parser.add_argument(arg, type=Path)
    parser.add_argument('--reference', type=Path, help='0.9.3 benchmark for paired timing')
    main(**vars(parser.parse_args()))
