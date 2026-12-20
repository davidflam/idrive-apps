# SPDX-License-Identifier: GPL-3.0-or-later
import csv
from dataclasses import replace
from pathlib import Path
import tempfile
import unittest

import map_queue as queue
import map_trace
from test_map_trace import START, MAP, NATIVE


class QueueTest(unittest.TestCase):
    def test_detail_is_local_to_layer_and_window(self):
        cpu = 'cpu layer 7: main us/write plan 10 prepare 11 pack 12 index 13 upload 14 flush 15'
        lines = [START, MAP, NATIVE, cpu, 'planner layer 7: 4 plans 1 idle',
                 'map RD layer 7 profile 1 plans 3', cpu.replace('7:', '8:'),
                 MAP, NATIVE, cpu.replace('7:', '8:')]
        _, (first, second), _ = map_trace.session(lines, 20)
        self.assertEqual(first.stage_cpu, tuple(range(10, 16)))
        self.assertEqual((first.plans, first.idle, first.rd_plans), (4, 1, 3))
        self.assertEqual(second.stage_cpu, ())
        self.assertFalse(queue.active(first))

    def test_no_join_across_stops_or_restarts(self):
        row = map_trace.Window(100, 4096, 0, 5100, 0, 1000, 1000, 0, 100, 25,
                               cycle_fresh=100, cycle_cpu_us=500, cycle_queue_us=250,
                               stage_cpu=(1,)*6, plans=100, rd_plans=100)
        self.assertTrue(queue.active(row))
        for kw in (dict(holds=1), dict(cycle_gaps=1), dict(idle=1), dict(rd_plans=99)):
            self.assertFalse(queue.active(replace(row, **kw)))
        rows = [replace(row, ended=5.1*i, cycle_queue_us=i*500) for i in range(4)]
        run, = queue.sequences(rows)
        self.assertEqual((len(run), run[0], run[-1]), (487, 0, 3))
        for kw in (dict(pid=42), dict(layer=5), dict(ended=35)):
            with self.assertRaises(ValueError):
                queue.sequences(rows[:-1]+[replace(rows[-1], **kw)])

    def test_one_stretch_and_only_optimized_stages_scaled(self):
        model = queue.Model([(10, 1)]*6, (1, 1), (0, 1))
        self.assertEqual(model.costs(2, dict(plan=.5, pack=.5, index=1)),
                         [15, 1.5, 135, 13.5])
        self.assertEqual(queue.affine([1, 2, 3], [3, 2, 1]), (2, 0))
        self.assertEqual(queue.affine([1, 2], [0, 5]), (0, 2))

    def test_reference_is_scaled_only_by_paired_measurements(self):
        row = dict(target=24, ticks=487, changed=487, fresh=487, writes=487, holds=0,
                   pixels=1, settled=1, gap_max_ms=42, kib_s=3800, psnr=36,
                   fresh_fps=24, rd_plans=487, plan=2, pack=3, index=1)
        with tempfile.TemporaryDirectory() as tmp:
            folder = Path(tmp)
            for i in range(1, 4):
                for name, plan in [('reference', 2), ('new', 1 if i < 3 else 100)]:
                    with (folder/f'{name}-{i}.csv').open('w') as out:
                        writer = csv.DictWriter(out, fieldnames=row)
                        writer.writeheader()
                        writer.writerow(dict(row, plan=plan))
            fixed = queue.scales_for(folder, False)['new']
            paired = queue.scales_for(folder, True)
            self.assertEqual(paired['reference'], fixed)
            self.assertEqual(paired['new'], dict(fixed, plan=fixed['plan']/2))

            unity = dict.fromkeys(queue.FIELDS, 1.)
            self.assertEqual(queue.scales_for(folder, False, unity), dict(new=unity))
            self.assertEqual(queue.scales_for(folder, True, unity, index_only=True),
                             dict(reference=unity, new=unity))
            for i in (1, 2):
                with (folder/f'new-{i}.csv').open('w') as out:
                    writer = csv.DictWriter(out, fieldnames=row)
                    writer.writeheader()
                    writer.writerow(dict(row, plan=1, pack=2, index=.8))
            paired = queue.scales_for(folder, True, unity, index_only=True)
            self.assertEqual(paired['new'], dict(plan=1, pack=1, index=.8))

    def test_fps_uses_elapsed_time_and_held_out_pressure_bands(self):
        row = map_trace.Window(100, 4096, 0, 5000, 0, 1000, 1000, 0, 100, 25,
                               cycle_fresh=100, cycle_cpu_us=500, cycle_queue_us=500,
                               stage_cpu=(1000,)*6, sample_ms=1000)
        self.assertAlmostEqual(queue.weighted_fps([(row, 20), (replace(row, frames=24), 24)]),
                               124/6)
        rows = [replace(row, payload=4096+i, blocks=1000+i, work=25+i,
                        cycle_queue_us=500+i, queue_ms=100*(i%10)) for i in range(20)]
        result = queue.validation(rows, byte_io=True)
        bands = result['by_pressure']
        self.assertEqual([bands[k]['windows'] for k in map_trace.PRESSURES], [8, 4, 8])
        self.assertEqual(bands['severe']['observed_fps'], 20)
        self.assertAlmostEqual(bands['severe']['predicted_fps'], 20)

    def test_io_uses_bytes_and_one_scheduler_stretch(self):
        model = queue.Model([(10, 1)]*6, (1, 1), (0, 1), byte_io=True)
        row = map_trace.Window(100, 4096, 0, 5100, 0, 1000, 1000, 0, 100, 25,
                               cycle_fresh=100, cycle_cpu_us=500, cycle_queue_us=500)
        base = model.estimate(row)[0]
        self.assertEqual(model.estimate(replace(row, payload=row.payload+row.writes))[0], base+4)
        self.assertEqual(model.estimate(replace(row, blocks=row.blocks+row.writes))[0], base+8)

    def test_bursts_preserve_order_and_remove_long_term_pressure(self):
        rows = [dict(sequence=i, done_us=i*42000, layer=3, fresh=1,
                     tiles=10, stage_us=30 if i % 2 else 10, flush_us=0)
                for i in range(488)]
        rows[-1]['tiles'] = 30
        start, factors = queue.burst_factors(rows, [(10, 1)])
        self.assertEqual(start, 1)
        self.assertEqual(factors[:2], [1.5, .5])
        self.assertAlmostEqual(sum(factors), 487)
        rows[240]['fresh'] = 0
        with self.assertRaises(ValueError):
            queue.burst_factors(rows, [(10, 1)])
