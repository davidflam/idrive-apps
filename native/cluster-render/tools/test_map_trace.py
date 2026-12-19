# SPDX-License-Identifier: GPL-3.0-or-later
import io
import math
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

    def test_latest_drive_and_pid_inference_without_start_line(self):
        _, rows, _ = trace.session([MAP, NATIVE,
                                     MAP.replace('2026-12-14 10:10', '2026-12-14 18:10'),
                                     NATIVE.replace('2026-12-14 10:10', '2026-12-14 18:10')], 20)
        current, parked = trace._latest_drive(rows)
        self.assertEqual((len(current), len(parked)), (1, 1))
        self.assertEqual(current[0].pid, 0)
        samples = trace._samples([
            '2026-12-14T18:10:10.980Z dt=1000 cpu=cluster-render/17451:12/34[17451:5/30]'])
        trace._scheduler(current, samples)
        self.assertEqual((current[0].pid, current[0].cpu_ms, current[0].queue_ms),
                         (17451, 5, 30))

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

    def test_09140_ignores_corrupt_t8_but_keeps_other_diagnostics(self):
        start = START.replace('0.9.132', '0.9.140')
        _, rows, _ = trace.session([start, MAP,
                                    'chroma layer 7: 50 blocks same 3 t8=27/30',
                                    'regions layer 7: sampled s4=50/2/3/4/5/1', NATIVE], 20)
        stats = trace.summary(rows)
        self.assertTrue(math.isnan(stats['uv8']))
        self.assertEqual((stats['flat'], stats['le8']), (4, 10))

    def test_empirical_distribution_keeps_workload_pressure_correlation(self):
        rows = []
        for blocks, wait, count in ((1000, 100, 3), (20000, 500, 2), (45000, 700, 1)):
            for _ in range(count):
                rows.append(trace.Window(
                    frames=90, payload=1024, holds=0, ms=5000, age=20,
                    blocks=blocks*100, rgb=blocks*80, tail=0, writes=100,
                    work=20, plan=10, pack=5, index=5,
                    sample_ms=5000, queue_ms=5*wait))
        cells = trace.empirical_distribution(rows)
        self.assertEqual([(cell['scene'], cell['pressure'], cell['windows']) for cell in cells],
                         [('light', 'normal', 3), ('busy', 'moderate', 2),
                          ('peak', 'severe', 1)])
        self.assertAlmostEqual(sum(cell['duration_pct'] for cell in cells), 100)
        self.assertEqual(cells[-1]['queue_ms_s'], 700)

    def test_instrumented_cycle_keeps_cpu_and_queue_separate(self):
        cycle = ('2026-12-14 10:10:10.995 I cycle layer 7: 2 fresh us total 100000 '
                 'image 10000 timer 40000 ready 5000 work 40000 diag 5000 '
                 'cpu 70000 queue 30000 sync 20000 gaps 0')
        _, rows, _ = trace.session([MAP, cycle, NATIVE], 20)
        row = rows[0]
        self.assertEqual((row.cycle_fresh, row.cycle_cpu_us, row.cycle_queue_us),
                         (2, 70000, 30000))

    def test_cycle_after_native_is_attached_and_bad_component_sum_is_ignored(self):
        good = ('cycle layer 7: 2 fresh us total 100000 image 10000 timer 40000 '
                'ready 5000 work 40000 diag 5000 cpu 1 queue 2 sync 3 gaps 0')
        _, rows, _ = trace.session([MAP, NATIVE, good], 20)
        self.assertEqual(rows[0].cycle_fresh, 2)
        _, rows, _ = trace.session([MAP, good.replace('total 100000', 'total 99999'), NATIVE], 20)
        self.assertEqual(rows[0].cycle_fresh, 0)
        other = MAP.replace('20 fps', '24 fps')
        _, rows, _ = trace.session([MAP, NATIVE, other, good, NATIVE], 20)
        self.assertEqual(rows[0].cycle_fresh, 0)

if __name__ == '__main__':
    unittest.main()
