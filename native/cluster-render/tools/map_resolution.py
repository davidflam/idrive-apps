#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Audit map resolution evidence in a plain log or a woc log archive.

The report contains only parsed numeric settings and aggregate counts.  It
never copies journal text, navigation data, process command lines or paths
from inside the archive.
"""
import argparse
from collections import Counter
import json
from pathlib import Path
import re
import tarfile


PANEL = (1920, 720)
MAX_MEMBER = 64 * 1024 * 1024

LAYER_RE = re.compile(
    r"render: map layer on (?P<target>panel|map|cluster|center) \((?P<tw>\d+)x(?P<th>\d+)\), "
    r"quad (?P<qw>\d+)x(?P<qh>\d+) at -?\d+,-?\d+"
    r"(?P<tail>.*)$")
SPS_RE = re.compile(r"SPS from avb: [^\n]*?level [0-9.]+, (\d{1,4})x(\d{1,4}),")
QUAD_RE = re.compile(r"map on the whole panel, quad (\d{1,4})x(\d{1,4}) at ")
COVER_RE = re.compile(r"not sent: (\d+) rects, (\d+) of the frame's (\d{1,4})x(\d{1,4}) pixels")
TEXTURE_RE = re.compile(r"source (\d+)x(\d+), texture (\d+)x(\d+), sharpen requested ([01])")
SENT_RE = re.compile(r"sent at (?P<w>\d+)x(?P<h>\d+) \(scale (?P<scale>\d+)%\)")
CLUSTER_RE = re.compile(r"cluster_target panel: the map on the whole cluster, (?P<w>\d+)x(?P<h>\d+)")
PERF_RE = re.compile(
    r"render: map performance: stats (?P<stats>[01]), scale (?P<scale>\d+)%, "
    r"adaptive (?P<adaptive>[01]), profile (?P<profile>\d+), "
    r"fixed fps (?P<fps>\d+), gpu (?P<gpu>[01])")
ADAPT_RE = re.compile(r"render: adaptive map (?P<old>\d+)% -> (?P<new>\d+)%")
CONFIG_RE = re.compile(
    r"^\s*(?P<key>tex_size|cluster_target|tex_level_bits|always_packed|map_rd)\s*=\s*"
    r"(?P<value>panel|map|center|cluster|[0-3]|[0-9]{1,4}x[0-9]{1,4})(?=[#\s]|$)")


def _counter_rows(counter, names):
    rows = [dict(zip(names, key), count=count) for key, count in counter.items()]
    return sorted(rows, key=lambda row: tuple('' if row[name] is None else str(row[name])
                                              for name in names))


class Audit:
    def __init__(self):
        self.lines = 0
        self.matches = 0
        self.layers = Counter()
        self.streams = Counter()
        self.quads = Counter()
        self.masks = Counter()
        self.cluster_frames = Counter()
        self.performance = Counter()
        self.adaptive = Counter()
        self.config = {key: Counter() for key in
                       ('tex_size', 'cluster_target', 'tex_level_bits', 'always_packed', 'map_rd')}
        self.sharpen_failures = 0

    def add(self, line):
        self.lines += 1
        for pattern, counter in ((SPS_RE, self.streams), (QUAD_RE, self.quads), (COVER_RE, self.masks)):
            found = pattern.search(line)
            if found:
                counter[tuple(map(int, found.groups()))] += 1
                self.matches += 1
        match = LAYER_RE.search(line)
        if match:
            tail = match['tail']
            sent = SENT_RE.search(tail)
            texture = TEXTURE_RE.search(tail)
            source_w, source_h, tex_w, tex_h, requested = (
                tuple(map(int, texture.groups())) if texture else (None,)*5)
            self.layers[(match['target'], int(match['tw']), int(match['th']),
                         int(match['qw']), int(match['qh']),
                         tex_w if texture else int(sent['w']) if sent else None,
                         tex_h if texture else int(sent['h']) if sent else None,
                         int(sent['scale']) if sent else None,
                         'always_packed' in tail,
                         'part made to it by VPP' in tail,
                         'frame scaled to it' in tail, source_w, source_h, requested)] += 1
            self.matches += 1
        match = CLUSTER_RE.search(line)
        if match:
            self.cluster_frames[(int(match['w']), int(match['h']))] += 1
            self.matches += 1
        match = PERF_RE.search(line)
        if match:
            self.performance[tuple(int(match[name]) for name in
                                   ('stats', 'scale', 'adaptive', 'profile', 'fps', 'gpu'))] += 1
            self.matches += 1
        match = ADAPT_RE.search(line)
        if match:
            self.adaptive[(int(match['old']), int(match['new']))] += 1
            self.matches += 1
        match = CONFIG_RE.match(line)
        if match:
            self.config[match['key']][match['value']] += 1
            self.matches += 1
        if 'compositor: the map is drawn unsharpened:' in line:
            self.sharpen_failures += 1
            self.matches += 1

    def result(self, kind, members):
        layer_names = ('target', 'target_width', 'target_height', 'quad_width', 'quad_height',
                       'sent_width', 'sent_height', 'scale_percent', 'always_packed',
                       'vpp_part', 'head_unit_scaled', 'source_width', 'source_height', 'sharpen_requested')
        layers = _counter_rows(self.layers, layer_names)
        ratios = []
        native = False
        downscaled = False
        for row in layers:
            if row['target'] != 'panel':
                continue
            width = row['sent_width']
            height = row['sent_height']
            if width and height and row['target_width'] and row['target_height']:
                ratio = width * height / (row['target_width'] * row['target_height'])
                ratios.append(ratio)
                native |= (width, height) == PANEL
                downscaled |= ratio < .999
        for width, height in set(self.cluster_frames) | {item[2:] for item in self.masks}:
            if (width, height) == PANEL:
                native = True
            if width * height < PANEL[0] * PANEL[1]:
                downscaled = True
                ratios.append(width * height / (PANEL[0] * PANEL[1]))
        if any(row[1] > 100 for row in self.performance):
            downscaled = True
            ratios.extend((100 / row[1]) ** 2 for row in self.performance if row[1] > 100)

        # Older journals omit the sent size. A full panel quad and a
        # single masked texture size corroborate one another, even when
        # center and full-panel views are toggled during the drive.
        sizes = {item[2:] for item in self.masks}
        inferred = len(sizes) == 1 and any(q not in sizes for q in self.quads)
        resized = inferred or any(r['target'] == 'panel' and r['sent_width'] and
                      (r['quad_width'], r['quad_height']) != (r['sent_width'], r['sent_height'])
                      for r in layers)
        limitations = [
            'The journal records requested and transmitted sizes, not pixels sampled from the physical panel.',
            'A packed 1920x720 frame can still lose fine detail in its 4x4 colour blocks.',
            'Successful sharpening is not logged; only explicit shader failure can be proven.',
        ]
        if not layers:
            limitations.append('No map-layer creation line was found.')
        if any(self.config.values()):
            limitations.append(
                'Config values in an archive may include shipped defaults as well as the active files; '
                'layer lines are runtime evidence.')
        return {
            'schema': 1,
            'input': {'kind': kind, 'members_scanned': members, 'lines_scanned': self.lines},
            'evidence': {
                'avb_sps': _counter_rows(self.streams, ('width', 'height')),
                'full_panel_quads': _counter_rows(self.quads, ('width', 'height')),
                'cover': _counter_rows(self.masks, ('rectangles', 'pixels', 'width', 'height')),
                'cluster_frames': _counter_rows(self.cluster_frames, ('width', 'height')),
                'map_layers': layers,
                'performance': _counter_rows(
                    self.performance, ('stats', 'scale_percent', 'adaptive', 'profile', 'fixed_fps', 'gpu')),
                'adaptive_transitions': _counter_rows(self.adaptive, ('from_percent', 'to_percent')),
                'config_values': {key: dict(sorted(values.items())) for key, values in self.config.items()
                                  if values},
                'sharpen': {
                    'status': 'failed' if self.sharpen_failures else 'not_observable',
                    'explicit_failures': self.sharpen_failures,
                },
            },
            'assessment': {
                'native_1920x720_observed': native,
                'downscaling_observed': downscaled,
                'quad_resampling_observed': resized,
                'resampling_inferred_from_cover': inferred,
                'minimum_pixel_ratio': round(min(ratios), 6) if ratios else None,
                'matched_records': self.matches,
                'limitations': limitations,
            },
        }


def _plain_lines(path):
    with path.open('rb') as source:
        for raw in source:
            yield raw.decode(errors='replace')


def audit(path):
    path = Path(path)
    report = Audit()
    members = 1
    kind = 'plain'
    if tarfile.is_tarfile(path):
        kind = 'tar'
        members = 0
        with tarfile.open(path) as archive:
            for member in archive:
                if not member.isfile() or member.size > MAX_MEMBER:
                    continue
                source = archive.extractfile(member)
                if source is None:
                    continue
                members += 1
                for raw in source:
                    report.add(raw.decode(errors='replace'))
    else:
        for line in _plain_lines(path):
            report.add(line)
    return report.result(kind, members)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('log', type=Path, help='plain journal/log or .tar.gz woc archive')
    parser.add_argument('--pretty', action='store_true')
    args = parser.parse_args()
    print(json.dumps(audit(args.log), indent=2 if args.pretty else None, sort_keys=True))


if __name__ == '__main__':
    main()
