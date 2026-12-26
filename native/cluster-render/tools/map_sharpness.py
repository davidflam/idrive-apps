# SPDX-License-Identifier: GPL-3.0-or-later
"""Full-reference spatial sharpness diagnostics for RGB map frames.

``score`` compares the final RGB image with the uncompressed input.  Its
metrics are diagnostics rather than estimates of a display's physical MTF.
``slanted_edge_mtf`` is deliberately separate: it is meaningful only for a
controlled, high-contrast slanted-edge target whose angle is known.
"""

import math

import numpy as np


def _images(reference, actual):
    reference = np.asarray(reference)
    actual = np.asarray(actual)
    if reference.shape != actual.shape or reference.ndim != 3 or reference.shape[2] != 3:
        raise ValueError('reference and actual must have the same H x W x 3 shape')
    if reference.dtype != np.uint8 or actual.dtype != np.uint8:
        raise ValueError('reference and actual must be uint8 RGB images')
    if min(reference.shape[:2]) < 8:
        raise ValueError('images must be at least 8 x 8 pixels')
    return reference, actual


def _luma(rgb):
    rgb = rgb.astype(np.float64, copy=False)
    return .2126*rgb[..., 0] + .7152*rgb[..., 1] + .0722*rgb[..., 2]


def _mask(mask, shape):
    if mask is None:
        return np.ones(shape, dtype=bool)
    mask = np.asarray(mask)
    if mask.shape != shape:
        raise ValueError('mask must have the image H x W shape')
    return mask.astype(bool, copy=False)


def _box_mean(image, size):
    before = size // 2
    after = size - before - 1
    padded = np.pad(image, ((before, after), (before, after)), mode='reflect')
    integral = np.pad(padded, ((1, 0), (1, 0))).cumsum(0).cumsum(1)
    total = (integral[size:, size:] - integral[:-size, size:]
             - integral[size:, :-size] + integral[:-size, :-size])
    return total / (size*size)


def _gradient(image):
    # Sobel derivatives.  The common scale cancels in all relative metrics.
    padded = np.pad(image, 1, mode='reflect')
    gx = (padded[:-2, 2:] + 2*padded[1:-1, 2:] + padded[2:, 2:]
          - padded[:-2, :-2] - 2*padded[1:-1, :-2] - padded[2:, :-2])
    gy = (padded[2:, :-2] + 2*padded[2:, 1:-1] + padded[2:, 2:]
          - padded[:-2, :-2] - 2*padded[:-2, 1:-1] - padded[:-2, 2:])
    return np.hypot(gx, gy)


def _laplacian(image):
    padded = np.pad(image, 1, mode='reflect')
    return (padded[1:-1, :-2] + padded[1:-1, 2:] + padded[:-2, 1:-1]
            + padded[2:, 1:-1] - 4*padded[1:-1, 1:-1])


def _gaussian5(image):
    kernel = np.array([1, 4, 6, 4, 1], dtype=np.float64)/16
    padded = np.pad(image, ((0, 0), (2, 2)), mode='reflect')
    filtered = sum(kernel[i]*padded[:, i:i+image.shape[1]] for i in range(5))
    padded = np.pad(filtered, ((2, 2), (0, 0)), mode='reflect')
    return sum(kernel[i]*padded[i:i+image.shape[0]] for i in range(5))


def _log(image):
    return _laplacian(_gaussian5(image))


def _ssim_components(reference, actual, mask):
    window = min(7, reference.shape[0] | 1, reference.shape[1] | 1)
    mu_r = _box_mean(reference, window)
    mu_a = _box_mean(actual, window)
    var_r = np.maximum(0, _box_mean(reference*reference, window) - mu_r*mu_r)
    var_a = np.maximum(0, _box_mean(actual*actual, window) - mu_a*mu_a)
    cov = _box_mean(reference*actual, window) - mu_r*mu_a
    c1 = (0.01*255)**2
    c2 = (0.03*255)**2
    luminance = (2*mu_r*mu_a+c1) / (mu_r*mu_r+mu_a*mu_a+c1)
    structure = (2*cov+c2) / (var_r+var_a+c2)
    return (float(np.mean(luminance[mask])), float(np.mean(structure[mask])),
            float(np.mean((luminance*structure)[mask])))


def _downsample(image):
    height = image.shape[0] & ~1
    width = image.shape[1] & ~1
    return (image[:height:2, :width:2] + image[1:height:2, :width:2]
            + image[:height:2, 1:width:2] + image[1:height:2, 1:width:2]) / 4


def _downsample_mask(mask):
    height = mask.shape[0] & ~1
    width = mask.shape[1] & ~1
    return (mask[:height:2, :width:2] | mask[1:height:2, :width:2]
            | mask[:height:2, 1:width:2] | mask[1:height:2, 1:width:2])


def _erode_mask(mask, radius):
    if radius == 0:
        return mask
    size = 2*radius+1
    padded = np.pad(mask.astype(np.uint8), radius, mode='constant')
    integral = np.pad(padded, ((1, 0), (1, 0))).cumsum(0).cumsum(1)
    count = (integral[size:, size:] - integral[:-size, size:]
             - integral[size:, :-size] + integral[:-size, :-size])
    eroded = count == size*size
    return eroded if np.any(eroded) else mask


def _multiscale_ssim(reference, actual, mask):
    # Standard five-scale weights, truncated and renormalised for small inputs.
    weights = np.array([.0448, .2856, .3001, .2363, .1333])
    structures = []
    luminance = 1.0
    while len(structures) < len(weights):
        lum, struct, _ = _ssim_components(reference, actual, _erode_mask(mask, 3))
        structures.append(max(0, struct))
        luminance = max(0, lum)
        if min(reference.shape) < 16:
            break
        reference = _downsample(reference)
        actual = _downsample(actual)
        mask = _downsample_mask(mask)
        if not np.any(mask):
            break
    used = weights[:len(structures)]
    used /= used.sum()
    # Luminance belongs to the coarsest scale.  The other scales contribute
    # contrast/structure, as in MS-SSIM.
    factors = np.asarray(structures)
    factors[-1] *= luminance
    return float(np.prod(np.maximum(factors, 1e-12)**used))


def score(reference, actual, mask=None):
    """Return full-reference sharpness diagnostics for two RGB frames.

    Higher is better for ``gradient_retention``, ``edge_contrast_ratio``,
    ``ms_ssim`` and ``thin_detail_recall``.  Lower is better for ``gmsd`` and
    ``hfen``.  A mask selects visible pixels; it does not turn these metrics
    into a saliency or text-recognition model.
    """
    reference, actual = _images(reference, actual)
    visible = _mask(mask, reference.shape[:2])
    if not np.any(visible):
        raise ValueError('mask selects no pixels')
    ref = _luma(reference)
    out = _luma(actual)
    grad_ref = _gradient(ref)
    grad_out = _gradient(out)
    positive = grad_ref[visible]
    edge_threshold = max(8.0, float(np.percentile(positive, 75)))
    edges = visible & (grad_ref >= edge_threshold)
    if not np.any(edges):
        edges = visible
    gradient_retention = np.minimum(grad_ref[edges], grad_out[edges]).sum()
    gradient_retention /= max(1e-12, grad_ref[edges].sum())
    edge_contrast_ratio = np.median(grad_out[edges] / np.maximum(grad_ref[edges], 1e-12))

    c = 170.0  # Common GMSD constant for 8-bit luminance.
    gradient_similarity = ((2*grad_ref*grad_out+c)
                           / (grad_ref*grad_ref+grad_out*grad_out+c))
    gmsd = float(np.std(gradient_similarity[visible]))

    lap_ref = _log(ref)
    lap_out = _log(out)
    hfen = np.sqrt(np.mean((lap_out[visible]-lap_ref[visible])**2))
    hfen /= max(1e-12, np.sqrt(np.mean(lap_ref[visible]**2)))

    # A high-pass polarity/strength check is a cheap legibility proxy for thin
    # strokes and route lines.  It is intentionally named as a proxy, not OCR.
    detail_ref = ref - _box_mean(ref, 3)
    detail_out = out - _box_mean(out, 3)
    detail_strength = np.abs(detail_ref[visible])
    detail_threshold = max(4.0, float(np.percentile(detail_strength, 75)))
    details = visible & (np.abs(detail_ref) >= detail_threshold)
    preserved = ((detail_ref[details]*detail_out[details] > 0)
                 & (np.abs(detail_out[details]) >= .5*np.abs(detail_ref[details])))

    _, _, single_ssim = _ssim_components(ref, out, _erode_mask(visible, 3))
    return {
        'gradient_retention': float(gradient_retention),
        'edge_contrast_ratio': float(edge_contrast_ratio),
        'gmsd': gmsd,
        'hfen': float(hfen),
        'ssim': single_ssim,
        'ms_ssim': _multiscale_ssim(ref, out, visible),
        'thin_detail_recall': float(np.mean(preserved)) if preserved.size else 1.0,
    }


def _mtf_crossing(mtf, frequencies, level):
    below = np.flatnonzero(mtf <= level)
    if not below.size:
        # The crossing is above the sampled image's Nyquist limit.  It is
        # indeterminate, rather than evidence of perfect resolution.
        return float('nan')
    at = int(below[0])
    if at == 0:
        return float(frequencies[0])
    left, right = mtf[at-1], mtf[at]
    fraction = (left-level) / max(1e-12, left-right)
    return float(frequencies[at-1] + fraction*(frequencies[at]-frequencies[at-1]))


def _edge_mtf(image, angle_degrees, oversample):
    height, width = image.shape
    radians = math.radians(angle_degrees)
    yy, xx = np.indices((height, width), dtype=np.float64)
    distance = ((xx-(width-1)/2)*math.cos(radians)
                + (yy-(height-1)/2)*math.sin(radians))
    bins = np.rint((distance-distance.min())*oversample).astype(np.int64)
    count = np.bincount(bins.ravel())
    esf = np.bincount(bins.ravel(), weights=image.ravel(), minlength=len(count))
    valid = count > 0
    if valid.sum() < 32:
        raise ValueError('slanted edge has too few populated distance bins')
    positions = np.arange(len(count))
    esf = np.interp(positions, positions[valid], esf[valid]/count[valid])
    low = np.percentile(esf, 10)
    high = np.percentile(esf, 90)
    if high-low < 32:
        raise ValueError('slanted edge contrast must be at least 32 levels')
    if esf[-1] < esf[0]:
        esf = -esf
    lsf = np.diff(esf)
    lsf *= np.hanning(len(lsf))
    spectrum = np.abs(np.fft.rfft(lsf))
    if spectrum[0] <= 1e-12:
        raise ValueError('slanted edge has no measurable transition')
    mtf = spectrum/spectrum[0]
    frequencies = np.fft.rfftfreq(len(lsf), d=1/oversample)
    keep = frequencies <= .5
    return mtf[keep], frequencies[keep]


def slanted_edge_mtf(reference, actual, edge_angle_degrees, oversample=4):
    """Measure relative MTF50/MTF10 on a controlled slanted-edge target.

    ``edge_angle_degrees`` is the normal of the edge relative to the x axis.
    Near-axis normals are rejected because they do not provide useful
    sub-pixel sampling.  Returned frequencies are cycles per pixel.
    """
    reference, actual = _images(reference, actual)
    if not isinstance(oversample, int) or not 2 <= oversample <= 16:
        raise ValueError('oversample must be an integer from 2 through 16')
    slant = abs(edge_angle_degrees) % 90
    slant = min(slant, 90-slant)
    if slant < 1 or slant > 15:
        raise ValueError('controlled edge normal must be slanted by 1 to 15 degrees')
    ref_mtf, frequencies = _edge_mtf(_luma(reference), edge_angle_degrees, oversample)
    out_mtf, out_frequencies = _edge_mtf(_luma(actual), edge_angle_degrees, oversample)
    if not np.array_equal(frequencies, out_frequencies):
        raise AssertionError('MTF frequency grids differ')
    result = {}
    for level, name in ((.5, 'mtf50'), (.1, 'mtf10')):
        ref = _mtf_crossing(ref_mtf, frequencies, level)
        out = _mtf_crossing(out_mtf, frequencies, level)
        result['reference_'+name] = ref
        result['actual_'+name] = out
        result['relative_'+name] = out/ref if ref > 0 and np.isfinite(out) else float('nan')
    return result
