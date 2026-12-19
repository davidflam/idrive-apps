#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Check sustained native Google Maps updates over the entire measured clip."""
import csv
import sys


def check(row):
    for key, expected in [('target', 24), ('ticks', 487), ('changed', 487), ('fresh', 487),
                          ('writes', 487), ('holds', 0), ('pixels', 1), ('settled', 1)]:
        if int(row[key]) != expected:
            raise ValueError(f'{key} was {row[key]}, expected {expected}')
    if not (0 < float(row['kib_s']) <= 4950 and 0 < int(row['gap_max_ms']) <= 42
            and float(row['psnr']) >= 32 and float(row['fresh_fps']) == 24):
        raise ValueError('expected 24 fps, <=4950 KiB/s, gap <=42 ms and PSNR >=32 dB')


if __name__ == '__main__':
    with open(sys.argv[1], newline='') as source:
        result, = csv.DictReader(source)
    try:
        check(result)
    except ValueError as error:
        sys.exit(f'Google Maps 24 fps failed: {error}')
    print('Google Maps 24 fps passed')
