# SPDX-License-Identifier: GPL-3.0-or-later
"""Exercise map_bench with generated NV12 frames. No media or decoder required."""
import csv
import os
import subprocess
import tempfile
import unittest
from pathlib import Path

from check_google24 import check


BENCH = Path(os.environ.get('BUILD', 'build')) / 'host/map_bench'
PLANE = 1920*720
STRIDE = PLANE*3//2


class VideoTest(unittest.TestCase):
    def replay(self, path, fps=25, *args):
        return subprocess.run([str(BENCH), '--nv12', str(fps), str(path), *args],
                              stdout=subprocess.PIPE, universal_newlines=True)

    def test_google24_requires_complete_delivery(self):
        good = dict(target=24, ticks=487, changed=487, fresh=487, writes=487, holds=0,
                    pixels=1, settled=1, gap_max_ms=42, kib_s=4950, psnr=32, fresh_fps=24)
        check(good)
        for key, value in [('changed', 486), ('fresh', 486), ('holds', 1), ('gap_max_ms', 43),
                           ('kib_s', 4951), ('psnr', 31.99), ('pixels', 0), ('settled', 0)]:
            with self.assertRaises(ValueError):
                check(dict(good, **{key: value}))

    def test_missing_partial_and_short_input(self):
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / 'invalid.nv12'
            self.assertEqual(self.replay(path).returncode, 2)
            with path.open('wb') as f:
                for n in (12*STRIDE, 13*STRIDE-1, 13*STRIDE+1):
                    f.truncate(n)
                    self.assertEqual(self.replay(path).returncode, 2)

    def test_changed_visible_samples_and_cadence(self):
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / 'samples.nv12'
            a = bytearray([128])*STRIDE
            with path.open('wb') as f:
                for _ in range(12):
                    f.write(a)
                for i in range(10):
                    a[:64] = bytes([i*16])*64  # hidden top-left corner
                    a[300*1920:300*1920+128] = bytes([128+i%2])*128  # rounds to 128
                    for y in range(300, 372):
                        start = y*1920+920
                        a[start:start+80] = bytes([40 if i < 3 or i >= 8 else 192])*80
                    f.write(a)
            run = self.replay(path, 24, '--heavy')
            self.assertEqual(run.returncode, 0, run.stdout)
            row, = csv.DictReader(run.stdout.splitlines())
            self.assertGreater(int(row['contended']), 0)
            self.assertEqual(row['settled'], '1')
            for fps in (20, 24, 25):
                run = self.replay(path, fps)
                self.assertEqual(run.returncode, 0, run.stdout)
                row, = csv.DictReader(run.stdout.splitlines())
                self.assertEqual((row['ticks'], row['changed'], row['fresh']), ('10', '3', '3'))
                self.assertEqual(float(row['fresh_fps']), fps*3/10)
                self.assertEqual(int(row['gap_max_ms']), 20000//fps - 15000//fps)
                self.assertEqual((row['pixels'], row['settled']), ('1', '1'))
                self.assertGreater(float(row['blocks']), 0)
                for key in ('plan', 'pack', 'index', 'stage_mean', 'stage_p95'):
                    self.assertGreaterEqual(float(row[key]), 0)


if __name__ == '__main__':
    unittest.main()
