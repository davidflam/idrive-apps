# SPDX-License-Identifier: GPL-3.0-or-later
from importlib.util import find_spec
import unittest

if find_spec('numpy'):
    import numpy as np
    import map_sharpness
else:
    np = map_sharpness = None


def blur(image):
    value = image.astype(np.uint16)
    padded = np.pad(value, ((0, 0), (1, 1), (0, 0)), mode='edge')
    value = (padded[:, :-2] + 2*padded[:, 1:-1] + padded[:, 2:]) // 4
    padded = np.pad(value, ((1, 1), (0, 0), (0, 0)), mode='edge')
    return ((padded[:-2] + 2*padded[1:-1] + padded[2:]) // 4).astype(np.uint8)


def map_pattern(height=96, width=128):
    image = np.full((height, width, 3), 42, dtype=np.uint8)
    image[12:15, 5:-5] = (235, 235, 235)
    image[25:27, 5:-5] = (20, 200, 245)
    image[40:78, 20:23] = (220, 220, 220)
    image[48:51, 20:105] = (220, 220, 220)
    image[60:69:2, 35:95:4] = (245, 245, 245)
    return image


def slanted_target(angle=5, height=128, width=160):
    radians = np.deg2rad(angle)
    yy, xx = np.indices((height, width))
    distance = ((xx-(width-1)/2)*np.cos(radians)
                + (yy-(height-1)/2)*np.sin(radians))
    mono = np.where(distance >= 0, 224, 24).astype(np.uint8)
    return np.repeat(mono[..., None], 3, axis=2)


@unittest.skipUnless(np is not None, 'requires the optional sharpness environment')
class SharpnessTest(unittest.TestCase):
    def test_identity_is_exact(self):
        image = map_pattern()
        result = map_sharpness.score(image, image)
        self.assertAlmostEqual(result['gradient_retention'], 1)
        self.assertAlmostEqual(result['edge_contrast_ratio'], 1)
        self.assertAlmostEqual(result['gmsd'], 0)
        self.assertAlmostEqual(result['hfen'], 0)
        self.assertAlmostEqual(result['ssim'], 1)
        self.assertAlmostEqual(result['ms_ssim'], 1)
        self.assertAlmostEqual(result['thin_detail_recall'], 1)

    def test_blur_is_detected_by_every_sharpness_measure(self):
        reference = map_pattern()
        result = map_sharpness.score(reference, blur(blur(reference)))
        self.assertLess(result['gradient_retention'], .9)
        self.assertLess(result['edge_contrast_ratio'], .9)
        self.assertGreater(result['gmsd'], .05)
        self.assertGreater(result['hfen'], .3)
        self.assertLess(result['ssim'], .99)
        self.assertLess(result['ms_ssim'], .99)
        self.assertLess(result['thin_detail_recall'], .9)

    def test_mild_blur_is_worse_than_identity_but_better_than_strong_blur(self):
        reference = map_pattern()
        mild = map_sharpness.score(reference, blur(reference))
        strong = map_sharpness.score(reference, blur(blur(reference)))
        self.assertGreater(mild['gradient_retention'], strong['gradient_retention'])
        self.assertLess(mild['hfen'], strong['hfen'])
        self.assertGreater(mild['ssim'], strong['ssim'])
        self.assertGreater(mild['ms_ssim'], strong['ms_ssim'])

    def test_mask_excludes_a_degraded_region(self):
        reference = map_pattern()
        actual = reference.copy()
        actual[:, :64] = blur(reference)[:, :64]
        mask = np.zeros(reference.shape[:2], dtype=bool)
        mask[:, 64:] = True
        self.assertAlmostEqual(map_sharpness.score(reference, actual, mask)['ms_ssim'], 1)
        self.assertLess(map_sharpness.score(reference, actual)['ms_ssim'], 1)

    def test_rejects_invalid_inputs(self):
        image = map_pattern()
        with self.assertRaisesRegex(ValueError, 'uint8'):
            map_sharpness.score(image.astype(float), image)
        with self.assertRaisesRegex(ValueError, 'mask'):
            map_sharpness.score(image, image, np.ones((2, 2)))
        with self.assertRaisesRegex(ValueError, 'no pixels'):
            map_sharpness.score(image, image, np.zeros(image.shape[:2], dtype=bool))

    def test_slanted_edge_mtf_reports_relative_blur(self):
        reference = blur(slanted_target())
        result = map_sharpness.slanted_edge_mtf(reference, blur(blur(reference)), 5)
        self.assertGreater(result['reference_mtf50'], 0)
        self.assertGreater(result['reference_mtf10'], result['reference_mtf50'])
        self.assertLess(result['relative_mtf50'], .9)
        self.assertLess(result['relative_mtf10'], .9)
        exact = map_sharpness.slanted_edge_mtf(reference, reference, 5)
        self.assertAlmostEqual(exact['relative_mtf50'], 1)
        self.assertAlmostEqual(exact['relative_mtf10'], 1)

    def test_mtf_rejects_uncontrolled_targets(self):
        target = slanted_target()
        with self.assertRaisesRegex(ValueError, 'slanted'):
            map_sharpness.slanted_edge_mtf(target, target, 0)
        flat = np.full_like(target, 64)
        with self.assertRaisesRegex(ValueError, 'contrast'):
            map_sharpness.slanted_edge_mtf(flat, flat, 5)


if __name__ == '__main__':
    unittest.main()
