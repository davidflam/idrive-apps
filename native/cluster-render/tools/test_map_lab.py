# SPDX-License-Identifier: GPL-3.0-or-later
import csv
import os
from pathlib import Path
import subprocess
import tempfile
import unittest

import map_lab


class LabTest(unittest.TestCase):
    def test_gate_checks_real_delivery_independently_from_ideal_clock(self):
        ideal = dict(target=24, ticks=487, changed=487, fresh=487, writes=487, holds=0,
                     pixels='1', settled='1', gap_max_ms=42, kib_s=4800, psnr=36,
                     fresh_fps=24, ssim=.975)
        loop = dict(ideal, replaced=0, model_p95_ms=49, model_p99_ms=79)
        self.assertEqual(map_lab.issues(ideal, loop), [])
        for field, value in [('pixels', '0'), ('ssim', .96), ('psnr', 'nan'),
                             ('replaced', 1), ('fresh', 486), ('model_p95_ms', 51),
                             ('model_p99_ms', 81), ('fresh_fps', 23.5), ('kib_s', 5000)]:
            self.assertTrue(map_lab.issues(ideal, dict(loop, **{field: value})), field)

    def test_perceptual_screen_selects_hardest_windows_and_missing_ticks(self):
        complexity = [0] * 487
        complexity[100:196] = [10] * 96
        ticks = [dict(tick=str(i), ssim='.98', psnr='36') for i in range(487)]
        for row in ticks:
            row['fresh'] = '1'
        ticks[130]['ssim'] = '.90'
        results = map_lab.perceptual(ticks, complexity)
        self.assertEqual([(r['start'], r['end']) for r in results[:3]],
                         [(100, 123), (100, 147), (100, 195)])
        self.assertLess(results[1]['ssim'], .98)
        missing = ticks[:130] + ticks[131:]
        self.assertEqual(map_lab.perceptual(missing, complexity)[1]['delivered'], 47)

    def test_complexity_fixture_requires_every_google_tick(self):
        with tempfile.TemporaryDirectory() as tmp:
            fixture = Path(tmp)/'complexity.csv'
            fixture.write_text('tick,changed\n0,1\n')
            with self.assertRaises(ValueError):
                map_lab.read_complexity(fixture)

    def test_calibrated_tick_reader_accepts_replacement_gaps(self):
        with tempfile.TemporaryDirectory() as tmp:
            trace = Path(tmp)/'loop.ticks'
            fields = map_lab.TICK_FIELDS
            with trace.open('w', newline='') as target:
                writer = csv.DictWriter(target, fields)
                writer.writeheader()
                for tick in (0, 2, 5):
                    writer.writerow({key: tick if key in ('tick', 'source_ms') else 1
                                     for key in fields})
            self.assertEqual([row['tick'] for row in map_lab.delivered_ticks(trace)], [0, 2, 5])

            with self.assertRaises(ValueError):
                map_lab.load_ticks(trace)

    def test_perception_columns_and_nonfinite_similarity(self):
        with tempfile.TemporaryDirectory() as tmp:
            trace = Path(tmp)/'extended.ticks'
            fields = map_lab.TICK_FIELDS + map_lab.PERCEPTION_FIELDS
            with trace.open('w', newline='') as target:
                writer = csv.DictWriter(target, fields)
                writer.writeheader()
                for i in range(487):
                    writer.writerow(dict(dict.fromkeys(fields, 1), tick=i, source_ms=42*i,
                                         psnr=35, ssim='nan', edge_recall=.95))
            ticks = map_lab.load_ticks(trace)
            output = Path(tmp)/'results.csv'
            map_lab.write_perceptual(output, ticks, [0]*487)
            with output.open() as source:
                results = list(csv.DictReader(source))
            self.assertEqual(len(results), 4)
            for row in results:
                self.assertEqual(row['blocked_by'], 'SSIM')
                self.assertAlmostEqual(float(row['edge_recall']), .95)

    def test_tick_reader_accepts_empty_quality_and_infinity(self):
        values = ['0', '0', '0', '0', '0', '0', '0',
                  '0', '0', '0', '0', '', '']
        exact = ['1', '42', '1', '1', '8', '1', '1',
                 '1', '1', '1', '3', 'inf', '1']
        with tempfile.NamedTemporaryFile(mode='w', newline='') as file:
            writer = csv.writer(file)
            writer.writerow(map_lab.TICK_FIELDS)
            writer.writerow(values)
            writer.writerow(exact)
            file.flush()
            rows = map_lab.load_ticks(file.name)
        self.assertTrue(rows[0]['psnr'] != rows[0]['psnr'])
        self.assertEqual(rows[1]['psnr'], float('inf'))

    def test_replay_merges_superseded_delta_and_rejects_invalid_inputs(self):
        bench = Path(os.environ.get('BUILD', 'build'))/'host/map_bench'
        with tempfile.TemporaryDirectory() as tmp:
            clip = Path(tmp)/'samples.nv12'
            curve = Path(tmp)/'model'
            image = bytearray([128]) * (1920*720*3//2)
            with clip.open('wb') as f:
                for frame in range(36):
                    for y in range(285, 350):
                        start = y*1920+760+(frame%10)*32
                        image[start:start+32] = bytes([16 if frame//10%2 else 220])*32
                    f.write(image)
            video = map_lab.run(bench, clip, Path(tmp)/'v.csv', True, 1)
            self.assertEqual(len(map_lab.load_ticks(Path(tmp)/'v.ticks')), 24)
            self.assertEqual(int(video['replaced']), 0)
            curve.write_text('0 10000 80000\n86400 10000 80000\n')
            loop = map_lab.run(bench, clip, Path(tmp)/'loop.csv', True, 1, curve)
            self.assertGreater(int(loop['replaced']), 0)
            self.assertEqual(loop['pixels'], '1')
            self.assertEqual(loop['settled'], '1')
            self.assertEqual(float(loop['model_p95_ms']), 90)
            rd = map_lab.run(bench, clip, Path(tmp)/'rd.csv', False, 0, curve, rd=1)
            self.assertGreater(int(rd['rd_plans']), 0)
            self.assertEqual((rd['pixels'], rd['settled']), ('1', '1'))
            self.assertGreater(int(rd['replaced']), 0)
            # The slow first tick supersedes tick 1. Its large cost
            # must never leak into the next delivered source tick.
            prefix = 'QUEUE1\n90000 0 0 0 0\n500000 0 0 0 0\n'
            curve.write_text(prefix + '10000 0 0 0 0\n'*22)
            queue = map_lab.run(bench, clip, Path(tmp)/'queue.csv', False, 0, curve, rd=1)
            self.assertEqual(int(queue['replaced']), 1)
            self.assertEqual((queue['pixels'], queue['settled']), ('1', '1'))
            curve.write_text('QUEUE2\n' + '10000 0 0 0 0 0.1\n'*24)
            by_bytes = map_lab.run(bench, clip, Path(tmp)/'io.csv', False, 0, curve, rd=1)
            self.assertGreater(float(by_bytes['model_p95_ms']), 10)
            self.assertEqual((by_bytes['pixels'], by_bytes['settled']), ('1', '1'))
            for bad in ('QUEUE2\n' + '10000 0 0 0 0 -1\n'*24, '', '0 1 -1', '12 10 5\n10 11 4', '0 10 20\ninvalid',
                        prefix, prefix + '10000 0 0 0 0\n'*23,
                        prefix + '10000 -1 0 0 0\n'*22):
                curve.write_text(bad)
                run = subprocess.run([str(bench), '--nv12', '24', str(clip)],
                                     env=dict(os.environ, MAP_CURVE=str(curve)))
                self.assertNotEqual(run.returncode, 0)


if __name__ == '__main__':
    unittest.main()
