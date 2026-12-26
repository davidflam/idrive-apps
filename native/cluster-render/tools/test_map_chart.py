# SPDX-License-Identifier: GPL-3.0-or-later
from importlib.util import find_spec
from pathlib import Path
import json
import tempfile
import unittest

if find_spec('numpy') and find_spec('PIL'):
    import numpy as np
    from PIL import Image, ImageFilter
    import map_chart
    import map_sharpness
else:
    np = map_chart = map_sharpness = None


@unittest.skipUnless(np is not None, 'requires the optional sharpness environment')
class MapChartTest(unittest.TestCase):
    def test_generation_is_reproducible_and_animated(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            manifest = map_chart.generate(root)
            expected = (map_chart.WARM+map_chart.FRAMES)*map_chart.STRIDE
            for scene in ('day', 'night'):
                a = root/(scene+'.nv12')
                self.assertEqual(a.stat().st_size, expected)
                self.assertGreater(len(set(manifest['scenes'][scene]['offsets'])), 1)
                with a.open('rb') as source:
                    one = source.read(map_chart.STRIDE)
                    two = source.read(map_chart.STRIDE)
                self.assertNotEqual(one, two)
                rgb_a, offset_a, cells_a = map_chart.frame(scene, 7)
                rgb_b, offset_b, cells_b = map_chart.frame(scene, 7)
                self.assertTrue(np.array_equal(rgb_a, rgb_b))
                self.assertEqual((offset_a, cells_a), (offset_b, cells_b))
            with (root/'day.nv12').open('rb') as day, (root/'night.nv12').open('rb') as night:
                self.assertNotEqual(day.read(map_chart.STRIDE), night.read(map_chart.STRIDE))
            self.assertEqual(json.loads((root/'manifest.json').read_text())['frames'], 24)

    def test_template_classifier_is_blind_to_ground_truth_and_detects_blur(self):
        bank = map_chart.templates()
        clean_correlations = []
        blurred_correlations = []
        for character in map_chart.ALPHABET:
            clean = map_chart.glyph(character)
            blurred = np.asarray(Image.fromarray(clean).filter(ImageFilter.GaussianBlur(1.2)))
            predicted, correlation, _ = map_chart.classify(clean, bank)
            blurred_prediction, blurred_correlation, _ = map_chart.classify(blurred, bank)
            self.assertEqual(predicted, character)
            self.assertEqual(blurred_prediction, character)
            clean_correlations.append(correlation)
            blurred_correlations.append(blurred_correlation)
        self.assertGreater(np.mean(clean_correlations), np.mean(blurred_correlations))

    def test_resized_chart_uses_only_pixels_inside_the_patch(self):
        rect = map_chart.EDGE_RECT
        self.assertEqual(map_chart.panel_rect(rect, 720), rect)
        x, y, w, h = map_chart.panel_rect(rect, 646)
        self.assertGreaterEqual((y+.5)*720/646, rect[1]+.5)
        self.assertLessEqual((y+h-.5)*720/646, rect[1]+rect[3]-.5)
        restored = map_chart.restore_text(np.full((h, w, 3), 60), rect, 646)
        self.assertEqual(restored.shape, (rect[3], rect[2], 3))
        self.assertTrue(np.allclose(restored, 60))

    def test_chart_edge_has_finite_identity_and_blur_mtf(self):
        patch = np.asarray(Image.fromarray(map_chart._edge_patch()).convert('RGB'))
        blurred = np.asarray(Image.fromarray(patch).filter(ImageFilter.GaussianBlur(1)))
        exact = map_sharpness.slanted_edge_mtf(patch, patch, map_chart.EDGE_ANGLE)
        soft = map_sharpness.slanted_edge_mtf(patch, blurred, map_chart.EDGE_ANGLE)
        for name in ('mtf50', 'mtf10'):
            self.assertAlmostEqual(exact['relative_'+name], 1)
            self.assertTrue(np.isfinite(soft['relative_'+name]))
            self.assertLess(soft['relative_'+name], 1)


if __name__ == '__main__':
    unittest.main()
