# SPDX-License-Identifier: GPL-3.0-or-later
import importlib.util
import os
from pathlib import Path
import tempfile
import unittest

import map_frontier
import map_queue

if importlib.util.find_spec('numpy'):
    import numpy as np
    import map_optics as optics
else:
    np = None

LIB = Path(os.environ.get('BUILD', 'build'))/'host/map_project.so'


class FrontierTest(unittest.TestCase):
    def test_repricing_keeps_unit_costs_separate_from_changed_volume(self):
        model = map_queue.Model([(10., 1.)]*6, (1., 1.), (0., 1.), True)
        base = dict(blocks=10, plan=20, pack=20, index=20)
        trial = dict(blocks=5, plan=15, pack=15, index=12)
        baseline, candidate = map_frontier.prices([[base]*3, [trial]*3], model)
        self.assertEqual(baseline, dict(plan=1, pack=1, index=1))
        self.assertEqual(candidate, dict(plan=1, pack=1, index=.8))
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp)/'burst.curve'
            map_queue.write_curve(path, model, [0.]*487, baseline, 42, [2.]*487)
            lines = path.read_text().splitlines()
            self.assertEqual(len(lines), 488)
            self.assertEqual(list(map(float, lines[1].split())), [20, 2, 100, 6, 42, 4])
            with self.assertRaises(ValueError):
                map_queue.write_curve(path, model, [0.]*487, baseline, stretch=[1.])

    def test_fused_price_conserves_work_moved_between_counters(self):
        model = map_queue.Model([(10., 1.), (0., 0.), (20., 2.)] + [(10., 1.)]*3,
                                (1., 1.), (0., 1.), True)
        ref = dict(blocks=10, plan=20, pack=40, index=20)
        # Fewer blocks. All fitting time moved to the scan counter.
        trial = dict(blocks=5, plan=36, pack=0, index=9)
        samples = [[ref]*3, [trial]*3]
        self.assertEqual(map_frontier.prices(samples, model, 'fused')[1],
                         dict(plan=.8, pack=.8, index=.6))
        self.assertEqual(map_frontier.prices(samples, model, 'index')[1],
                         dict(plan=1, pack=1, index=.6))

    def test_pareto_is_not_a_release_decision(self):
        a = dict(fps=24, p05_ssim=.98, kib_s=4200, hfen=.1)
        b = dict(a, fps=23)
        c = dict(a, fps=22, kib_s=3800)
        map_frontier.frontier([a, b, c])
        self.assertEqual([r['pareto'] for r in (a, b, c)], [True, False, True])
        row = dict(target=24, ticks=487, changed=487, fresh=487, writes=487,
                   holds=0, replaced=0, pixels='1', settled='1', gap_max_ms=43,
                   fresh_fps=24, psnr=29.5, ssim=.98, kib_s=4000,
                   model_p95_ms=40, model_p99_ms=45)
        stats = {k: {'p05': 1} for k in ('ssim', 'ms_ssim', 'edge_contrast_ratio')}
        reasons = map_frontier.screening(row, stats, [dict(delivered=23, frames=24, ssim=.99)])
        for reason in ('PSNR', 'hard windows', 'gap'):
            self.assertIn(reason, reasons)


@unittest.skipIf(np is None, 'requires optional numpy')
class ProjectionTest(unittest.TestCase):
    def test_hold_is_scored_against_the_current_source(self):
        ticks = np.array([0, 2, 4])
        self.assertEqual([optics.source_tick(ticks, i) for i in range(6)], [0, 0, 1, 1, 2, 2])
        with self.assertRaises(ValueError):
            optics.source_tick(ticks, -1)

    def test_gradient_is_applied_in_panel_coordinates(self):
        rgb = np.full((8, 8, 3), 230, dtype='u1')
        self.assertTrue(np.array_equal(optics.fade(rgb, (880, 210, 8, 8)), rgb))
        self.assertTrue(np.all(optics.fade(rgb, (20, 210, 8, 8)) < 70))

    def test_bad_trace(self):
        with tempfile.TemporaryDirectory() as folder:
            raw, packed = Path(folder)/'clip', Path(folder)/'trace'
            with raw.open('wb') as f:
                f.truncate((optics.WARM+2)*optics.STRIDE)
            for ticks in ([0, 0], [1, 0], [0, 2]):
                records = np.zeros(2, dtype=optics.RECORD)
                records['tick'] = ticks
                records.tofile(packed)
                with self.assertRaises(ValueError):
                    optics.Replay(LIB, raw, packed, 646)

    @unittest.skipUnless(LIB.exists(), 'build map_project.so to exercise the native projection')
    def test_linear_interpolation_across_a_block_boundary(self):
        with tempfile.TemporaryDirectory() as folder:
            raw, packed = Path(folder)/'clip', Path(folder)/'trace'
            with raw.open('wb') as f:
                f.seek(optics.WARM*optics.STRIDE)
                for y in (51, 155):
                    f.write(bytes([y])*(1920*720)+bytes([128])*(1920*360))
            records = np.zeros(1, dtype=optics.RECORD)
            records['blocks'][0, 480*8:960*8] = 255
            records.tofile(packed)
            replay = optics.Replay(LIB, raw, packed, 646)
            ref, nearest, shown = replay.pair(1, (0, 0, 8, 8))
            self.assertTrue(np.all(ref == 155))
            self.assertEqual(shown, 0)
            self.assertEqual(list(nearest[3:5, 0, 0]), [0, 255])
            replay.linear = True
            ref, filtered, _ = replay.pair(0, (0, 0, 8, 8))
            self.assertTrue(np.all(ref == 51))
            self.assertAlmostEqual(filtered[3, 0, 0], 255*(3.5*720/646-3.5), delta=1)
            with self.assertRaises(ValueError):
                replay.pair(0, (0, 640, 8, 8))
