#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Generate and score a controlled 1920x720 map sharpness chart.

The recognition score is a closed-set template test over synthetic labels.
It is useful for comparing the same renderer settings, but is not OCR and
does not predict recognition of arbitrary real map text.
"""
import argparse
import csv
import json
import math
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw, ImageFilter, ImageFont

import map_sharpness


W, H, WARM, FRAMES, FPS = 1920, 720, 12, 24, 24
STRIDE = W*H*3//2
FONT = Path('/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf')
FONT_SIZE = 18
CELL = (18, 26)
ALPHABET = '0123456789ABCEGILMNORSTUV'
LABELS = ('RUA LIMA', 'VIA NORTE', 'RUA SETE')
TEXT_ORIGIN = (250, 220)
EDGE_RECT = (1490, 238, 256, 256)
EDGE_ANGLE = 5.0
THIN_RECT = (720, 205, 430, 250)


def _font():
    if not FONT.is_file():
        raise FileNotFoundError('required deterministic DejaVu Sans Mono font is missing')
    return ImageFont.truetype(str(FONT), FONT_SIZE)


def glyph(character, foreground=235, background=24):
    """Render one deterministic closed-set character cell."""
    if character not in ALPHABET:
        raise ValueError('character is outside the chart alphabet')
    image = Image.new('L', CELL, background)
    draw = ImageDraw.Draw(image)
    bounds = draw.textbbox((0, 0), character, font=_font())
    x = (CELL[0]-(bounds[2]-bounds[0]))//2-bounds[0]
    y = (CELL[1]-(bounds[3]-bounds[1]))//2-bounds[1]
    draw.text((x, y), character, font=_font(), fill=foreground)
    return np.asarray(image)


def templates():
    return {character: glyph(character) for character in ALPHABET}


def _normalise(patch):
    value = np.asarray(patch, dtype=np.float64)
    value -= np.mean(value)
    norm = np.linalg.norm(value)
    return value.ravel()/norm if norm > 1e-9 else np.zeros(value.size)


def classify(patch, bank=None):
    """Choose a character without receiving its ground-truth label."""
    bank = bank or templates()
    observed = _normalise(patch)
    scores = sorted(((float(observed @ _normalise(model)), character)
                     for character, model in bank.items()), reverse=True)
    return scores[0][1], scores[0][0], scores[0][0]-scores[1][0]


def _edge_patch():
    width, height = EDGE_RECT[2:]
    yy, xx = np.indices((height, width))
    radians = math.radians(EDGE_ANGLE)
    distance = ((xx-(width-1)/2)*math.cos(radians)
                + (yy-(height-1)/2)*math.sin(radians))
    pixels = np.where(distance >= 0, 224, 24).astype(np.uint8)
    # A controlled optical pre-blur puts both MTF50 and MTF10 below Nyquist.
    return np.asarray(Image.fromarray(pixels).filter(ImageFilter.GaussianBlur(1.15)))


def _transform(point, angle, scale, shift):
    x, y = point[0]-W/2, point[1]-H/2
    radians = math.radians(angle)
    return (W/2 + scale*(x*math.cos(radians)-y*math.sin(radians)) + shift,
            H/2 + scale*(x*math.sin(radians)+y*math.cos(radians)))


def _background(draw, night, frame):
    background = (25, 35, 53) if night else (225, 232, 224)
    draw.rectangle((0, 0, W, H), fill=background)
    angle = 2.8*math.sin(2*math.pi*frame/(WARM+FRAMES))
    scale = 1 + .035*math.cos(2*math.pi*frame/(WARM+FRAMES))
    shift = 7*math.sin(2*math.pi*frame/11)
    minor = (69, 83, 105) if night else (178, 188, 178)
    major = (104, 118, 137) if night else (250, 250, 245)
    route = (34, 190, 224) if night else (18, 145, 190)
    for x in range(-200, W+300, 95):
        draw.line([_transform((x, -200), angle, scale, shift),
                   _transform((x+220, H+200), angle, scale, shift)], fill=minor, width=2)
    for y in range(-100, H+200, 82):
        draw.line([_transform((-300, y), angle, scale, shift),
                   _transform((W+300, y-90), angle, scale, shift)], fill=minor, width=2)
    for x in (140, 620, 1120, 1660):
        draw.line([_transform((x, -200), angle, scale, shift),
                   _transform((x+160, H+200), angle, scale, shift)], fill=major, width=8)
    route_points = [_transform(p, angle, scale, shift) for p in
                    ((-50, 600), (380, 510), (700, 550), (990, 390), (1350, 420), (1980, 250))]
    draw.line(route_points, fill=route, width=7, joint='curve')


def _foreground(image, night, offset):
    draw = ImageDraw.Draw(image)
    card = (17, 22, 31) if night else (30, 34, 38)
    text = 235
    x0, y0 = TEXT_ORIGIN
    draw.rounded_rectangle((x0+offset-12, y0-12,
                            x0+offset+max(map(len, LABELS))*CELL[0]+12,
                            y0+len(LABELS)*(CELL[1]+9)+3), radius=9, fill=card)
    cells = []
    for row, label in enumerate(LABELS):
        for column, character in enumerate(label):
            if character == ' ':
                continue
            x = x0+offset+column*CELL[0]
            y = y0+row*(CELL[1]+9)
            image.paste(Image.fromarray(glyph(character, text, 24)).convert('RGB'), (x, y))
            cells.append(dict(character=character, rect=[x, y, CELL[0], CELL[1]]))

    edge = Image.fromarray(_edge_patch()).convert('RGB')
    image.paste(edge, (EDGE_RECT[0]+offset, EDGE_RECT[1]))
    tx, ty, tw, th = THIN_RECT
    tx += offset
    draw.rounded_rectangle((tx, ty, tx+tw, ty+th), radius=10, fill=card)
    for width, y in ((1, ty+38), (2, ty+78), (3, ty+120)):
        draw.line((tx+20, y, tx+tw-20, y+17), fill=(235, 235, 235), width=width)
    for width, x in ((1, tx+80), (2, tx+180), (3, tx+285)):
        draw.ellipse((x, ty+155, x+64, ty+219), outline=(25, 190, 225), width=width)
    return cells


def frame(scene, index):
    if scene not in ('day', 'night') or not 0 <= index < WARM+FRAMES:
        raise ValueError('invalid chart scene or frame')
    night = scene == 'night'
    offset = int(round(3*math.sin(2*math.pi*index/13)))
    image = Image.new('RGB', (W, H))
    _background(ImageDraw.Draw(image), night, index)
    cells = _foreground(image, night, offset)
    return np.asarray(image), offset, cells


def rgb_to_nv12(rgb):
    value = rgb.astype(np.float64)
    red, green, blue = value[..., 0], value[..., 1], value[..., 2]
    y = np.clip(np.rint(.299*red + .587*green + .114*blue), 0, 255).astype(np.uint8)
    u = -.168736*red - .331264*green + .5*blue + 128
    v = .5*red - .418688*green - .081312*blue + 128
    u = np.rint((u[::2, ::2]+u[1::2, ::2]+u[::2, 1::2]+u[1::2, 1::2])/4)
    v = np.rint((v[::2, ::2]+v[1::2, ::2]+v[::2, 1::2]+v[1::2, 1::2])/4)
    uv = np.empty((H//2, W), dtype=np.uint8)
    uv[:, 0::2] = np.clip(u, 0, 255).astype(np.uint8)
    uv[:, 1::2] = np.clip(v, 0, 255).astype(np.uint8)
    return y.tobytes()+uv.tobytes()


def generate(root):
    root = Path(root)
    root.mkdir(parents=True, exist_ok=True)
    manifest = dict(schema=1, width=W, height=H, fps=FPS, warm=WARM, frames=FRAMES,
                    edge_angle_degrees=EDGE_ANGLE, edge_rect=list(EDGE_RECT),
                    thin_rect=list(THIN_RECT), cell_size=list(CELL), scenes={})
    for scene in ('day', 'night'):
        offsets = []
        cells = None
        with (root/(scene+'.nv12')).open('wb') as output:
            for index in range(WARM+FRAMES):
                rgb, offset, frame_cells = frame(scene, index)
                output.write(rgb_to_nv12(rgb))
                offsets.append(offset)
                if index == WARM:
                    cells = frame_cells
        # Cell positions are recorded at measured tick zero.  Other frames
        # differ only by the manifest's integer foreground offset.
        manifest['scenes'][scene] = dict(offsets=offsets, cells=cells)
    (root/'manifest.json').write_text(json.dumps(manifest, indent=2)+'\n')
    return manifest


def _luma(rgb):
    value = rgb.astype(np.float64)
    return .2126*value[..., 0]+.7152*value[..., 1]+.0722*value[..., 2]


def _recognition(image, cells, bank):
    rows = []
    for cell in cells:
        x, y, w, h = cell['rect']
        predicted, correlation, margin = classify(_luma(image[y:y+h, x:x+w]), bank)
        rows.append((predicted == cell['character'], correlation, margin))
    return dict(accuracy=float(np.mean([r[0] for r in rows])),
                correlation=float(np.mean([r[1] for r in rows])),
                margin=float(np.mean([r[2] for r in rows])))


def panel_rect(rect, height):
    # Keep sample centres inside the chart patch, even with two taps.
    x, y, w, h = rect
    top = math.ceil((y+.5)*height/H-.5)
    end = math.floor((y+h-.5)*height/H-.5)+1
    return x, top, w, end-top


def restore_text(rgb, rect, height):
    # Resample both measured and reference labels onto the template grid.
    if height == H:
        return rgb
    top = panel_rect(rect, height)[1]
    y = (np.arange(rect[3])+rect[1]+.5)*height/H-.5-top
    y = np.clip(y, 0, len(rgb)-1)
    a = y.astype(int)
    w = (y-a)[:, None, None]
    return rgb[a]*(1-w)+rgb[np.minimum(a+1, len(rgb)-1)]*w


def score_replay(packed, root, scene, lib, sharp=False, height=H, linear=False):
    from map_optics import Replay
    root = Path(root)
    manifest = json.loads((root/'manifest.json').read_text())
    if scene not in manifest['scenes']:
        raise ValueError('scene is absent from chart manifest')
    replay = Replay(Path(lib), root/(scene+'.nv12'), Path(packed), height, linear)
    bank = templates()
    rows = []
    base_offset = manifest['scenes'][scene]['offsets'][WARM]
    base_cells = manifest['scenes'][scene]['cells']
    text_left = min(c['rect'][0] for c in base_cells)
    text_top = min(c['rect'][1] for c in base_cells)
    text_right = max(c['rect'][0]+c['rect'][2] for c in base_cells)
    text_bottom = max(c['rect'][1]+c['rect'][3] for c in base_cells)
    for tick in range(FRAMES):
        offset = manifest['scenes'][scene]['offsets'][WARM+tick]
        delta = offset-base_offset
        ex, ey, ew, eh = manifest['edge_rect']
        reference, actual, shown = replay.pair(tick, panel_rect((ex+offset, ey, ew, eh), height), sharp)
        # Vertical compression changes the angle of the edge normal.
        angle = math.atan(math.tan(math.radians(manifest['edge_angle_degrees']))*H/height)
        mtf = map_sharpness.slanted_edge_mtf(reference, actual, math.degrees(angle))
        rect = (text_left+delta, text_top, text_right-text_left, text_bottom-text_top)
        ref_text, out_text, _ = replay.pair(tick, panel_rect(rect, height), sharp)
        ref_text = restore_text(ref_text, rect, height)
        out_text = restore_text(out_text, rect, height)
        local_cells = [dict(character=c['character'],
                            rect=[c['rect'][0]-text_left, c['rect'][1]-text_top,
                                  c['rect'][2], c['rect'][3]]) for c in base_cells]
        recognised = _recognition(out_text, local_cells, bank)
        reference_recognition = _recognition(ref_text, local_cells, bank)
        tx, ty, tw, th = manifest['thin_rect']
        ref_thin, out_thin, _ = replay.pair(tick, panel_rect((tx+offset, ty, tw, th), height), sharp)
        thin_scores = map_sharpness.score(ref_thin, out_thin)
        rows.append(dict(tick=tick, shown=shown, **mtf,
                         template_accuracy=recognised['accuracy'],
                         template_correlation=recognised['correlation'],
                         template_margin=recognised['margin'],
                         reference_template_accuracy=reference_recognition['accuracy'],
                         **{key if key == 'thin_detail_recall' else 'thin_'+key: value
                            for key, value in thin_scores.items()}))
    keys = [key for key in rows[0] if key not in ('tick', 'shown')]
    summary = {key: dict(mean=float(np.mean([row[key] for row in rows])),
                         minimum=float(np.min([row[key] for row in rows]))) for key in keys}
    return rows, dict(schema=1, scene=scene, sharp=sharp, height=height, linear=linear,
                      stale=sum(row['tick'] != row['shown'] for row in rows), scores=summary,
                      recognition='closed-set synthetic template classification; not OCR')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest='command', required=True)
    make = commands.add_parser('generate')
    make.add_argument('--out', type=Path, required=True)
    score = commands.add_parser('score')
    score.add_argument('packed', type=Path)
    score.add_argument('--root', type=Path, required=True)
    score.add_argument('--scene', choices=['day', 'night'], required=True)
    score.add_argument('--lib', type=Path, default=Path('build/host/map_project.so'))
    score.add_argument('--height', type=int, choices=[646, 720], default=H)
    score.add_argument('--linear', action='store_true')
    score.add_argument('--sharp', action='store_true')
    score.add_argument('--out', type=Path, required=True)
    args = parser.parse_args()
    if args.command == 'generate':
        manifest = generate(args.out)
        print(args.out, {scene: len(data['offsets']) for scene, data in manifest['scenes'].items()})
        return
    rows, report = score_replay(args.packed, args.root, args.scene, args.lib, args.sharp, args.height, args.linear)
    args.out.parent.mkdir(parents=True, exist_ok=True)
    args.out.write_text(json.dumps(report, indent=2, allow_nan=False)+'\n')
    with args.out.with_suffix('.csv').open('w', newline='') as output:
        writer = csv.DictWriter(output, rows[0])
        writer.writeheader()
        writer.writerows(rows)
    print(args.out, report['stale'], {key: round(value['mean'], 4)
                                     for key, value in report['scores'].items()})


if __name__ == '__main__':
    main()
