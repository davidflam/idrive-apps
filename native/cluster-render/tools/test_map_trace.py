# SPDX-License-Identifier: GPL-3.0-or-later
import io
import contextlib
import tarfile
import tempfile
import unittest

import map_trace as trace


START = '2026-12-14 23:10:01.112 I start: cluster-render 0.9.132, pid 77'
MAP = ('2026-12-14 10:10:10.987 I map layer 7: 1920x720 at 20 fps, 3 frames, '
       '8192 bytes, 2 holds in 5000 ms, 42.5 ms mean offer to flush, '
       'blocks flat 1 two 2 luma 3 rgb 94 tail 17')
NATIVE = ('2026-12-14 10:10:11.001 I native layer 7: 4 writes, mean ms plan 3.00 '
          'mark 1.00 shift 0.00 pack 5.00 index 6.00 upload 7.00 flush 8.00')


class TraceTest(unittest.TestCase):
    def test_rotation_boot_boundary_and_clock_reset(self):
        files = {
            'data/cluster-render.log': [NATIVE, START, NATIVE, MAP,
                                        NATIVE.replace('layer 7', 'layer 8'), NATIVE],
            'data/cluster-render.log.1': [START, MAP, NATIVE, MAP],
            'data/samples.log': [
                ('2026-12-14T10:10:10.500Z dt=1000 cpu=cluster-render/77:12.0/34.0'
                 '[77:5.0/30.0 78:7.0/4.0]')],
            'run-cluster-render-status.txt': ['upload: cap 5500 KB/s'],
        }
        stream = io.BytesIO()
        with tarfile.open(fileobj=stream, mode='w:gz') as archive:
            for path, lines in files.items():
                data = '\n'.join(lines).encode()
                member = tarfile.TarInfo(path)
                member.size = len(data)
                archive.addfile(member, io.BytesIO(data))
        with tempfile.NamedTemporaryFile() as f:
            f.write(stream.getvalue())
            f.flush()
            version, cap, rows, prior = trace.read_archive(f.name, 20)
        self.assertEqual((version, cap, len(rows), len(prior)), ('0.9.132', 5500, 1, 2))
        self.assertEqual(rows[0].blocks, 100)  # tail is part of RGB
        self.assertEqual(rows[0].work, 30)
        self.assertEqual((rows[0].pid, rows[0].cpu_ms, rows[0].queue_ms, rows[0].sample_ms),
                         (77, 5, 30, 1000))

    def test_no_stale_pairs_or_substitution_of_old_sessions(self):
        for lines in ([MAP, NATIVE.replace('11.001', '12.001')],
                      [MAP, START, NATIVE], [MAP, NATIVE, START],
                      [MAP, MAP.replace('20 fps', '25 fps'), NATIVE]):
            with self.assertRaises(ValueError):
                trace.session(lines, 20)
        _, rows, prior = trace.session([START, MAP, NATIVE, START.replace('132', '133'),
                                        MAP, NATIVE], 20)
        self.assertEqual((len(rows), len(prior)), (1, 0))

    def test_weighting_and_diagnostic_samples(self):
        _, rows, _ = trace.session([MAP, 'chroma layer 7: 50 blocks same 3 t8=40/30',
                                    'regions layer 7: sampled s4=50/2/3/4/5/1', NATIVE,
                                    MAP.replace('3 frames', '2 frames').replace('42.5', '10.0'),
                                    NATIVE.replace('4 writes', '6 writes')], 20)
        stats = trace.summary(rows)
        self.assertEqual((stats['frames'], stats['writes'], stats['holds']), (5, 10, 4))
        self.assertEqual((stats['fps'], stats['kib'], stats['age']), (.5, 1.6, 29.5))
        self.assertEqual((stats['uv8'], stats['flat'], stats['le8']), (80, 4, 10))
        self.assertEqual((rows[0].plan, rows[0].pack, rows[0].index, rows[0].work),
                         (3, 5, 6, 30))

    def test_common_load_axis_and_absolute_errors(self):
        base = {s: dict(blocks=100*i, kib=10*i) for i, s in enumerate(trace.SCENES, 1)}
        new = {s: dict(blocks=10*i, kib=5*i) for i, s in enumerate(trace.SCENES, 1)}
        _, rows, _ = trace.session([MAP, NATIVE, MAP, NATIVE], 20)
        a, b = rows
        self.assertEqual(trace.estimate(a, base, new), 5)
        a.blocks = 600
        b.blocks = 2400
        self.assertEqual(trace.estimate(a, base, new), 7.5)
        self.assertEqual(trace.estimate(b, base, new), 25)
        a.payload, b.payload = 80*1024, 180*1024
        self.assertAlmostEqual(trace.error(rows, base), 100*40/260)

    def test_require_complete_checked_profiles(self):
        header = ('scene,fps,offers,writes,kib,blocks,rgb,tail,plan,pack,index,direct,single,'
                  'pair,square,psnr,pixels,settled,holds,uv8,flat,le8\n')
        data = ''.join(f'{s},25,125,100,200,10000,95,20,1,2,3,0,0,0,100,36,1,1,25,70,14,25\n'
                       for s in trace.SCENES)
        with tempfile.NamedTemporaryFile(mode='w') as f:
            f.write(header + data.replace("100,36,1,1", "100,inf,1,1", 1))
            f.flush()
            self.assertEqual(len(trace.load_bench(f.name, 25)), len(trace.SCENES))
            for bad in (data.split('peak')[0], data + data,
                        data.replace('36,1,1', '36,1,0'), data.replace('36,1,1', '31,1,1'),
                        data.replace('36,1,1', 'nan,1,1'), data.replace('200,10000', 'nan,10000')):
                f.seek(0)
                f.truncate()
                f.write(header + bad)
                f.flush()
                with self.assertRaises(ValueError):
                    trace.load_bench(f.name, 25)

    def test_google24_cost_projection_uses_car_stage_curve(self):
        def window(blocks, scene_cost):
            return trace.Window(100, 1024, 0, 5000, scene_cost, blocks*10, blocks, 0,
                                10, scene_cost, scene_cost/2, 0, 0, scene_cost/4,
                                scene_cost/8, 0, scene_cost/8)
        rows = [window(1000, 10), window(10000, 30), window(30000, 50)]
        for load, expected in [(10, 'light'), (40000, 'heavy')]:
            clamp = trace.hardware_cost(rows, load)
            self.assertTrue(clamp['clamped'])
            self.assertEqual((clamp['low_scene'], clamp['high_scene']), (expected, expected))
        cost = trace.hardware_cost(rows, 20000)
        self.assertEqual((cost['low_scene'], cost['high_scene']), ('medium', 'heavy'))
        self.assertAlmostEqual(sum(cost[k] for k in
                                   ('plan', 'mark', 'shift', 'pack', 'index', 'upload', 'flush')), 40)
        baseline = dict(blocks=20000, target=24, kib_write=100, fresh_fps=24,
                        plan=4, pack=4, index=4, stage_mean=12, stage_p95=14)
        current = dict(baseline, plan=3, pack=2, index=4, stage_mean=9, stage_p95=11)
        output = io.StringIO()
        with contextlib.redirect_stdout(output):
            trace.google24_projection(rows, current, 5500, baseline)
        said = output.getvalue()
        self.assertIn('host relative stage cost: plan -25.0%, pack -50.0%, index +0.0%', said)
        self.assertIn('stage-only capacity', said)
        self.assertIn('does not predict displayed FPS', said)

    def test_context_ignores_missing_wait_and_accepts_measured_rgb(self):
        _, rows, _ = trace.session([START, MAP, NATIVE, MAP, NATIVE], 20)
        rows[0].sample_ms, rows[0].queue_ms = 5000, 3000
        c = trace.workload_context(rows, dict(blocks=25, writes=4, fresh=3, rgb_pct=89))
        self.assertAlmostEqual(c[1], .89)
        self.assertAlmostEqual(c[2], 1/3)
        self.assertAlmostEqual(c[3], .6)

    def test_scheduler_aware_time_holdout(self):
        rows = []
        for i in range(40):
            pressure = (i % 5)/5
            cost = 10 + 50*pressure
            rows.append(trace.Window(
                frames=100, payload=1024, holds=0, ms=5000, age=cost,
                blocks=200000, rgb=180000, tail=0, writes=100, work=cost,
                plan=cost, sample_ms=5000, queue_ms=5000*pressure))
        validation = trace.calibration_validation(rows)
        self.assertEqual((validation['train'], validation['held']), (28, 12))
        self.assertLess(validation['wape'], validation['legacy_wape'])
        target = trace.workload_context(rows, dict(blocks=2000, writes=100, fresh=100))
        self.assertAlmostEqual(target[1], .9)
        self.assertGreater(target[3], .2)

    def test_google24_csv_validation(self):
        header = ('target,ticks,changed,fresh,writes,holds,fresh_fps,kib_s,kib_write,psnr,'
                  'pixels,settled,single,pair,square,direct,gap_p95_ms,gap_max_ms,blocks,'
                  'plan,pack,index,stage_mean,stage_p95\n')
        good = '24,487,487,487,487,0,24,4144,172.7,33.3,1,1,0,0,487,0,42,42,12000,3,4,5,12,14\n'
        with tempfile.NamedTemporaryFile(mode='w') as f:
            f.write(header + good)
            f.flush()
            self.assertEqual(trace.load_google24(f.name)['blocks'], 12000)
            for bad in (good + good, good.replace(',42,42,', ',42,83,'), good.replace(',12000', ',0'), good.replace(',33.3,', ',31,'),
                        good.replace(',24,4144', ',25,4144'), good.replace(',3,4,5,12,14', ',3,4,0,12,14')):
                f.seek(0)
                f.truncate()
                f.write(header + bad)
                f.flush()
                with self.assertRaises(ValueError):
                    trace.load_google24(f.name)

    def test_reject_swapped_benchmarks(self):
        old, pairs, squares = ({s: dict(pair=p, square=q) for s in trace.SCENES}
                               for p, q in ((0, 0), (125, 0), (0, 125)))
        with self.assertRaisesRegex(ValueError, 'in order'):
            trace.compare([], [], old, squares, pairs)


if __name__ == '__main__':
    unittest.main()
