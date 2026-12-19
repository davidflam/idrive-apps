# SPDX-License-Identifier: GPL-3.0-or-later
from importlib.util import find_spec
from pathlib import Path
import tempfile
import unittest

import map_cvvdp


class PerceptualPairTest(unittest.TestCase):
    def test_rejects_short_or_different_references(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            for name in ('base', 'candidate'):
                (root/(name+'.rgb')).write_bytes(b'abc')
                (root/(name+'.ref.rgb')).write_bytes(b'xyz')
            self.assertEqual(map_cvvdp.validate_pair(root, 3), map_cvvdp.digest(root/'base.ref.rgb'))
            (root/'candidate.rgb').write_bytes(b'ab')
            with self.assertRaisesRegex(ValueError, 'incomplete'):
                map_cvvdp.validate_pair(root, 3)
            (root/'candidate.rgb').write_bytes(b'abc')
            (root/'candidate.ref.rgb').write_bytes(b'xyZ')
            with self.assertRaisesRegex(ValueError, 'references differ'):
                map_cvvdp.validate_pair(root, 3)

    @unittest.skipUnless(find_spec('pycvvdp'), 'requires the optional ColorVideoVDP environment')
    def test_video_identity_beats_temporal_colour_error(self):
        import torch
        torch.set_num_threads(2)
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            shape = (8, 96, 128, 3)
            frame = bytes((64, 96, 144)) * (96*128)
            (root/'base.ref.rgb').write_bytes(frame*8)
            (root/'base.rgb').write_bytes((frame + bytes((192, 64, 32)) * (96*128))*4)
            (root/'candidate.rgb').write_bytes(frame*8)
            score = map_cvvdp.compare(root, shape, 12.3, .7, 300, 100, 1000)
            self.assertGreater(score['delta_jod'], 0)
            self.assertAlmostEqual(score['candidate'], 10, places=3)
            self.assertAlmostEqual(score['pixels_per_degree'], 80.188, places=2)
