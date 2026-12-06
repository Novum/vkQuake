#!/usr/bin/env python3
"""Build the editor's distance-field font atlas (fonts/quiver_ui.png + .json).

The engine reads the JSON layout that msdf-atlas-gen writes, so there are two
ways to produce the pair:

  make_ui_font.py FONT.ttf OUT_PREFIX --msdf-atlas-gen /path/to/msdf-atlas-gen
      Runs msdf-atlas-gen (https://github.com/Chlumsky/msdf-atlas-gen) for a
      true multi-channel field, which keeps corners sharp at any size.

  make_ui_font.py FONT.ttf OUT_PREFIX
      Built-in fallback needing only Pillow and NumPy. It writes a
      single-channel distance field into all three colour channels. The same
      shader draws it, but corners round off as text is enlarged.

Both write OUT_PREFIX.png and OUT_PREFIX.json.
"""
import argparse
import json
import math
import subprocess
import sys
from pathlib import Path

# ASCII, Latin-1, and the punctuation and symbols tool interfaces tend to need.
CHARSET = (list(range(0x20, 0x7F)) + list(range(0xA0, 0x100)) +
           [0x2013, 0x2014, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2026,
            0x2190, 0x2191, 0x2192, 0x2193, 0x2212, 0x25B4, 0x25B8, 0x25BE, 0x25C2, 0x2713, 0xFFFD])


def run_msdf_atlas_gen(tool, font, prefix, size, pixel_range):
    charset = prefix.with_suffix('.charset.txt')
    charset.write_text(', '.join(str(c) for c in CHARSET) + '\n')
    try:
        subprocess.run([str(tool), '-font', str(font), '-charset', str(charset), '-type', 'msdf', '-format', 'png',
                        '-size', str(size), '-pxrange', str(pixel_range), '-yorigin', 'bottom', '-pots',
                        '-imageout', str(prefix.with_suffix('.png')), '-json', str(prefix.with_suffix('.json'))],
                       check=True)
    finally:
        charset.unlink(missing_ok=True)


def nearest_set_distance(mask, limit):
    """Euclidean distance from each pixel centre to the nearest True pixel centre, capped at limit."""
    import numpy as np
    height, width = mask.shape
    columns = np.arange(width)[None, :].repeat(height, 0)
    big = 1 << 30
    left = np.maximum.accumulate(np.where(mask, columns, -big), axis=1)
    right = np.minimum.accumulate(np.where(mask, columns, big)[:, ::-1], axis=1)[:, ::-1]
    along = np.minimum(columns - left, right - columns).astype(np.float64)
    along = np.minimum(along, limit + 1.0)
    best = along * along
    padded = np.full((height + 2 * limit, width), (limit + 1.0) ** 2)
    padded[limit:limit + height] = along * along
    for dy in range(1, limit + 1):
        best = np.minimum(best, padded[limit - dy:limit - dy + height] + dy * dy)
        best = np.minimum(best, padded[limit + dy:limit + dy + height] + dy * dy)
    return np.minimum(np.sqrt(best), limit)


def builtin_generator(font_path, prefix, size, pixel_range, supersample):
    import numpy as np
    from PIL import Image, ImageDraw, ImageFont

    high = ImageFont.truetype(str(font_path), size * supersample)
    ascent, descent = high.getmetrics()
    pad = int(math.ceil(pixel_range / 2)) + 1
    limit = int(math.ceil(pixel_range / 2 * supersample)) + supersample
    missing = bytes(high.getmask('￿'))

    glyphs, cells = [], []
    for codepoint in CHARSET:
        ch = chr(codepoint)
        advance = high.getlength(ch) / (size * supersample)
        mask = high.getmask(ch)
        if codepoint != 0x20 and codepoint != 0xA0 and (mask.size[0] == 0 or bytes(mask) == missing):
            continue  # the font has no such glyph
        left, top, right, bottom = high.getbbox(ch, anchor='ls')
        if right <= left or bottom <= top or codepoint in (0x20, 0xA0):
            glyphs.append({'unicode': codepoint, 'advance': advance})
            continue
        # Cell in output pixels, relative to the pen origin on the baseline (y down).
        x0 = math.floor(left / supersample) - pad
        y0 = math.floor(top / supersample) - pad
        x1 = math.ceil(right / supersample) + pad
        y1 = math.ceil(bottom / supersample) + pad
        canvas = Image.new('L', ((x1 - x0) * supersample, (y1 - y0) * supersample), 0)
        ImageDraw.Draw(canvas).text((-x0 * supersample, -y0 * supersample), ch, font=high, fill=255, anchor='ls')
        inside = np.asarray(canvas) >= 128
        # Signed distance to the outline in output pixels, positive inside.
        signed = np.where(inside, nearest_set_distance(~inside, limit) - 0.5, 0.5 - nearest_set_distance(inside, limit))
        signed = signed.reshape(y1 - y0, supersample, x1 - x0, supersample).mean(axis=(1, 3)) / supersample
        field = np.clip(0.5 + signed / pixel_range, 0, 1)
        cells.append((codepoint, advance, x0, y0, x1, y1, np.round(field * 255).astype(np.uint8)))

    # Shelf packing, tallest first, with a one-pixel gap between cells.
    cells.sort(key=lambda c: (-(c[5] - c[3]), c[0]))
    area = sum((c[4] - c[2] + 1) * (c[5] - c[3] + 1) for c in cells)
    width = 1 << max(6, math.ceil(math.log2(math.sqrt(area * 1.15))))
    x = y = shelf = 1
    placed = []
    for cell in cells:
        w, h = cell[4] - cell[2], cell[5] - cell[3]
        if x + w + 1 > width:
            x, y, shelf = 1, y + shelf + 1, 0
        placed.append((cell, x, y))
        x += w + 1
        shelf = max(shelf, h)
    height = 1 << math.ceil(math.log2(y + shelf + 1))
    atlas = np.zeros((height, width), np.uint8)
    for (codepoint, advance, x0, y0, x1, y1, field), ax, ay in placed:
        w, h = x1 - x0, y1 - y0
        atlas[ay:ay + h, ax:ax + w] = field
        # Bounds run between texel centres, so linear filtering never reaches a neighbour.
        glyphs.append({'unicode': codepoint, 'advance': advance,
                       'planeBounds': {'left': (x0 + 0.5) / size, 'bottom': -(y1 - 0.5) / size,
                                       'right': (x1 - 0.5) / size, 'top': -(y0 + 0.5) / size},
                       'atlasBounds': {'left': ax + 0.5, 'bottom': height - (ay + h - 0.5),
                                       'right': ax + w - 0.5, 'top': height - (ay + 0.5)}})
    glyphs.sort(key=lambda g: g['unicode'])

    present = [chr(g['unicode']) for g in glyphs if g['unicode'] < 0x250]
    widths = {c: high.getlength(c) for c in present}
    kerning = []
    for a in present:
        for b in present:
            delta = (high.getlength(a + b) - widths[a] - widths[b]) / (size * supersample)
            if abs(delta) > 1e-4:
                kerning.append({'unicode1': ord(a), 'unicode2': ord(b), 'advance': delta})

    rgba = np.dstack([atlas, atlas, atlas, np.full_like(atlas, 255)])
    Image.fromarray(rgba, 'RGBA').save(prefix.with_suffix('.png'), optimize=True)
    scale = size * supersample
    description = {
        'atlas': {'type': 'sdf', 'distanceRange': pixel_range, 'size': size, 'width': width, 'height': height, 'yOrigin': 'bottom'},
        'metrics': {'emSize': 1, 'lineHeight': (ascent + descent) / scale, 'ascender': ascent / scale, 'descender': -descent / scale},
        'glyphs': glyphs, 'kerning': kerning}
    def rounded(value):
        if isinstance(value, float):
            return round(value, 5)
        if isinstance(value, dict):
            return {k: rounded(v) for k, v in value.items()}
        if isinstance(value, list):
            return [rounded(v) for v in value]
        return value
    prefix.with_suffix('.json').write_text(json.dumps(rounded(description), separators=(',', ':')) + '\n')
    return len(glyphs), len(kerning), width, height


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('font', type=Path)
    parser.add_argument('prefix', type=Path, help='output path without extension')
    parser.add_argument('--size', type=int, default=40, help='glyph em size in atlas texels (default 40)')
    parser.add_argument('--range', type=int, default=6, dest='pixel_range', help='distance range in atlas texels (default 6)')
    parser.add_argument('--supersample', type=int, default=8, help='built-in generator only (default 8)')
    parser.add_argument('--msdf-atlas-gen', type=Path, help='path to the msdf-atlas-gen executable')
    args = parser.parse_args()
    args.prefix.parent.mkdir(parents=True, exist_ok=True)
    if args.msdf_atlas_gen:
        run_msdf_atlas_gen(args.msdf_atlas_gen, args.font, args.prefix, args.size, args.pixel_range)
        print(f'wrote {args.prefix}.png and .json with msdf-atlas-gen')
    else:
        glyphs, kerning, width, height = builtin_generator(args.font, args.prefix, args.size, args.pixel_range, args.supersample)
        print(f'wrote {args.prefix}.png ({width}x{height}) and .json: {glyphs} glyphs, {kerning} kerning pairs, single-channel field')


if __name__ == '__main__':
    sys.exit(main())
