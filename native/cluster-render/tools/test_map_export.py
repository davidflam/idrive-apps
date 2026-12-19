# SPDX-License-Identifier: GPL-3.0-or-later
"""Check the optional RGB24 export used by offline perceptual metrics."""
import os
from pathlib import Path
import subprocess
import tempfile
import unittest


BENCH = Path(os.environ.get('BUILD', 'build')) / 'host/map_bench'
WIDTH, HEIGHT = 1920, 720
FRAME = WIDTH * HEIGHT * 3 // 2


class ExportTest(unittest.TestCase):
    def setUp(self):
        self.folder = tempfile.TemporaryDirectory()
        self.root = Path(self.folder.name)
        self.video = self.root / 'input.nv12'
        frame = bytearray([128]) * FRAME
        with self.video.open('wb') as output:
            for tick in range(14):
                frame[300*WIDTH+600:300*WIDTH+604] = bytes([32+tick*8])*4
                output.write(frame)

    def tearDown(self):
        self.folder.cleanup()

    def run_bench(self, values):
        env = dict(os.environ, **values)
        return subprocess.run([str(BENCH), '--nv12', '24', str(self.video)], env=env,
                              universal_newlines=True, stdout=subprocess.PIPE,
                              stderr=subprocess.PIPE)

    def test_exports_interleaved_rgb_frames_and_reference(self):
        prefix = self.root / 'sample'
        run = self.run_bench(dict(MAP_RGB_PREFIX=str(prefix), MAP_RGB_RECT='600,300,4,4',
                                  MAP_RGB_FRAMES='0,2'))
        self.assertEqual(run.returncode, 0, run.stderr)
        actual = (self.root/'sample.rgb').read_bytes()
        reference = (self.root/'sample.ref.rgb').read_bytes()
        self.assertEqual((len(actual), len(reference)), (2*4*4*3, 2*4*4*3))
        self.assertEqual(actual, reference)
        self.assertNotEqual(actual[:48], actual[48:])

    def test_rejects_partial_misaligned_negative_overflow_and_out_of_range_input(self):
        prefix = str(self.root/'invalid')
        cases = [
            dict(MAP_RGB_PREFIX=prefix),
            dict(MAP_RGB_PREFIX=prefix, MAP_RGB_RECT='1,0,4,4', MAP_RGB_FRAMES='0,1'),
            dict(MAP_RGB_PREFIX=prefix, MAP_RGB_RECT='-4,0,4,4', MAP_RGB_FRAMES='0,1'),
            dict(MAP_RGB_PREFIX=prefix, MAP_RGB_RECT='4294967292,0,4,4', MAP_RGB_FRAMES='0,1'),
            dict(MAP_RGB_PREFIX=prefix, MAP_RGB_RECT='0,0,4,4', MAP_RGB_FRAMES='2,1'),
        ]
        for env in cases:
            with self.subTest(env=env):
                run = self.run_bench(env)
                self.assertNotEqual(run.returncode, 0)
                self.assertIn('MAP_RGB_', run.stderr)

    def test_rejects_a_selected_tick_that_was_not_fresh(self):
        # Make both measured input frames byte-identical. The second source
        # tick is therefore not a fresh delivery.
        data = self.video.read_bytes()
        data = data[:13*FRAME] + data[12*FRAME:13*FRAME]
        self.video.write_bytes(data)
        run = self.run_bench(dict(MAP_RGB_PREFIX=str(self.root/'gap'),
                                  MAP_RGB_RECT='600,300,4,4', MAP_RGB_FRAMES='0,2'))
        self.assertNotEqual(run.returncode, 0)
        self.assertIn('not delivered completely', run.stderr)


if __name__ == '__main__':
    unittest.main()
