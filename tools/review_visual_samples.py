#!/usr/bin/env python3
"""Measure manually paired RGB captures; report review leads, not verdicts."""
import argparse
from dataclasses import dataclass
import json
import math
from pathlib import Path
import sys


MAX_PIXELS = 16_777_216


def pillow():
    try:
        from PIL import Image, ImageDraw
    except ImportError as error:
        raise ValueError('PNG and --sheet need Pillow; P6 PPM needs only Python') from error
    return Image, ImageDraw


def ppm_token(stream):
    token = bytearray()
    while not token:
        byte = stream.read(1)
        if not byte:
            raise ValueError('incomplete PPM header')
        if byte == b'#':
            stream.readline()
        elif not byte.isspace():
            token.extend(byte)
    while len(token) < 32:
        byte = stream.read(1)
        if byte.isspace():
            return bytes(token), byte
        if not byte or byte == b'#':
            break
        token.extend(byte)
    raise ValueError('invalid PPM header')


def image_size(width, height):
    if width <= 0 or height <= 0 or width * height > MAX_PIXELS:
        raise ValueError('invalid or oversized capture')


@dataclass(frozen=True)
class Frame:
    width: int
    height: int
    rgb: bytes

    @property
    def size(self):
        return self.width, self.height

    def rows(self, rect):
        x0, y0, x1, y1 = rect
        for y in range(y0, y1):
            start = y * self.width
            yield self.rgb[3 * (start + x0):3 * (start + x1)]


def read_frame(path):
    if path.suffix.lower() == '.ppm':
        with path.open('rb') as stream:
            magic, _ = ppm_token(stream)
            if magic != b'P6':
                raise ValueError('only binary P6 PPM is supported')
            width, height = (int(ppm_token(stream)[0]) for _ in range(2))
            image_size(width, height)
            maximum, separator = ppm_token(stream)
            if maximum != b'255':
                raise ValueError('PPM must have an 8-bit RGB range (255)')
            length = width * height * 3
            rgb = stream.read(length + 2)
            if separator == b'\r' and len(rgb) == length + 1 and rgb[:1] == b'\n':
                rgb = rgb[1:]
            if len(rgb) != length:
                raise ValueError('PPM raster length does not match the header')
            return Frame(width, height, rgb)
    if path.suffix.lower() != '.png':
        raise ValueError('expected a P6 .ppm or lossless .png')
    Image, _ = pillow()
    with path.open('rb') as stream:
        header = stream.read(25)
        if header[:8] != b'\x89PNG\r\n\x1a\n' or len(header) != 25 or header[24] > 8:
            raise ValueError('PNG must be a lossless capture of at most 8 bits per channel')
        stream.seek(0)
        with Image.open(stream, formats=['PNG']) as image:
            image_size(*image.size)
            if getattr(image, 'n_frames', 1) != 1:
                raise ValueError('animated PNG is not a single capture')
            if 'A' in image.getbands() or 'transparency' in image.info:
                if image.convert('RGBA').getchannel('A').getextrema()[0] != 255:
                    raise ValueError('transparent PNG: flatten it explicitly before review')
            return Frame(*image.size, image.convert('RGB').tobytes())


def rectangle(value, name):
    if (not isinstance(value, list) or len(value) != 4 or
            not all(type(v) is int for v in value) or min(value) < 0 or
            value[0] >= value[2] or value[1] >= value[3]):
        raise ValueError(f'{name} must be [left, top, right, bottom) in capture pixels')
    return tuple(value)


def partition(viewport, roi):
    """Split the ROI into disjoint nonempty rectangles in capture space."""
    l, t, r, b = roi
    x0, y0, x1, y1 = max(l, viewport[0]), max(t, viewport[1]), min(r, viewport[2]), min(b, viewport[3])
    if x0 >= x1 or y0 >= y1:
        return {'outside': roi}
    parts = {'inside': (x0, y0, x1, y1), 'above': (l, t, r, y0),
             'below': (l, y1, r, b), 'left': (l, y0, x0, y1), 'right': (x1, y0, r, y1)}
    return {name: box for name, box in parts.items() if box[0] < box[2] and box[1] < box[3]}


def intervals(totals, minimum, start):
    """Half-open runs of qualifying rows or columns, in capture coordinates."""
    runs = []
    for pos, count in enumerate(totals, start):
        if count >= minimum:
            if runs and runs[-1][1] == pos:
                runs[-1][1] += 1
            else:
                runs.append([pos, pos + 1])
    return runs


def black_region(frame, box, limit, fill):
    x0, y0, x1, y1 = box
    width, height = x1 - x0, y1 - y0
    exact_columns, near_columns = [0] * width, [0] * width
    exact_rows, near_rows = [], []
    for line in frame.rows(box):
        exact = near = 0
        for x, channels in enumerate(zip(line[::3], line[1::3], line[2::3])):
            peak = max(channels)
            if peak <= limit:
                near_columns[x] += 1
                near += 1
                if peak == 0:
                    exact_columns[x] += 1
                    exact += 1
        exact_rows.append(exact)
        near_rows.append(near)
    return {
        'rect': box, 'pixels': width * height,
        'exact_black_pixels': sum(exact_rows), 'near_black_pixels': sum(near_rows),
        'exact_bands': {'rows': intervals(exact_rows, width, y0),
                        'columns': intervals(exact_columns, height, x0)},
        'near_bands': {'rows': intervals(near_rows, math.ceil(width * fill), y0),
                       'columns': intervals(near_columns, math.ceil(height * fill), x0)},
    }


def totals(regions, names, keys):
    counts = {key: sum(regions[n][key] for n in names) for key in ('pixels', *keys)}
    return counts | {key.removesuffix('_pixels') + '_fraction':
                     counts[key] / counts['pixels'] if counts['pixels'] else None for key in keys}


def summarize(regions, *keys):
    return {'inside': totals(regions, [n for n in regions if n == 'inside'], keys),
            'outside': totals(regions, [n for n in regions if n != 'inside'], keys),
            'regions': regions}


def changes(before, after, box):
    x0, y0, x1, y1 = box
    changed = delta = peak = 0
    for old, new in zip(before.rows(box), after.rows(box), strict=True):
        if old == new:
            continue
        for i in range(0, len(old), 3):
            r, g, b = (abs(old[j] - new[j]) for j in (i, i + 1, i + 2))
            changed += bool(r or g or b)
            delta += r + g + b
            peak = max(peak, r, g, b)
    return {'rect': box, 'pixels': (x1 - x0) * (y1 - y0), 'changed_pixels': changed,
            'sum_abs_channel_delta': delta, 'max_channel_delta': peak}


def review(row, directory, limit, fill):
    # A missing explicit decision is a malformed manifest, not an implicit match.
    ident = row['id']
    match = row['match']
    intent = row.get('intent', 'unknown')
    if not isinstance(ident, str) or not ident.strip():
        raise ValueError('each sample needs a nonempty id')
    if match not in ('matched', 'unmatched') or intent not in ('stable', 'fade', 'unknown'):
        raise ValueError('match must be matched/unmatched; intent must be stable/fade/unknown')
    report = {'schema': 1, 'id': ident, 'intent': intent, 'match': match}
    if match == 'unmatched':
        return report | {'status': 'unmatched'}, None
    before, after = (read_frame(directory / row[key]) for key in ('before', 'after'))
    report['size'] = {'before': before.size, 'after': after.size}
    if before.size != after.size:
        return report | {'status': 'size_mismatch'}, None
    bounds = (0, 0, *before.size)
    viewport = rectangle(row['viewport'], 'viewport')
    roi = rectangle(row['roi'], 'roi') if 'roi' in row else bounds
    if any(box[2] > bounds[2] or box[3] > bounds[3] for box in (viewport, roi)):
        raise ValueError(f'{ident}: viewport/ROI outside capture')
    boxes = partition(viewport, roi)
    report.update(status='compared', viewport=viewport, roi=roi, near_black_limit=limit, near_band_fill=fill)
    for name, frame in [('before', before), ('after', after)]:
        report[name] = summarize({n: black_region(frame, box, limit, fill) for n, box in boxes.items()},
                                 'exact_black_pixels', 'near_black_pixels')
    report['rgb_change'] = summarize({n: changes(before, after, box) for n, box in boxes.items()},
                                     'changed_pixels')
    return report, (before, after, roi)


def sheet_row(images, sample_id, intent, Image, ImageDraw):
    before, after, roi = images
    tile_width, tile_height = 360, 232
    strip = Image.new('RGB', (2 * tile_width, tile_height), '#191919')
    draw = ImageDraw.Draw(strip)
    for i, (state, frame) in enumerate(zip(('before', 'after'), (before, after))):
        x = i * tile_width
        crop = Image.frombytes('RGB', frame.size, frame.rgb).crop(roi)
        crop.thumbnail((tile_width - 12, tile_height - 25), Image.Resampling.NEAREST)
        draw.text((x + 6, 6), f'{state} · {sample_id[:35]} ({intent})', fill='white')
        strip.paste(crop, (x + 6, 23))
    return strip


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('manifest', type=Path, help='JSON object with a samples array')
    parser.add_argument('--near-black', type=int, default=8, metavar='CHANNEL',
                        help='maximum R, G or B for near black (0–255, default 8)')
    parser.add_argument('--band-fill', type=float, default=.98,
                        help='minimum fraction of a region row/column that is near black (default .98)')
    parser.add_argument('--sheet', type=Path, help='optional before/after ROI contact sheet (.png)')
    parser.add_argument('--sheet-limit', type=int, default=12, help='maximum number of paired crops')
    args = parser.parse_args()
    if not 0 <= args.near_black <= 255 or not 0 < args.band_fill <= 1 or args.sheet_limit < 1:
        parser.error('expected 0–255 near-black, 0 < band-fill <= 1 and positive sheet-limit')
    try:
        if args.sheet:
            if args.sheet.suffix.lower() != '.png':
                raise ValueError('--sheet must be a .png output')
            Image, ImageDraw = pillow()
        rows = json.loads(args.manifest.read_text(encoding='utf-8'))['samples']
        if not isinstance(rows, list) or not rows:
            raise ValueError('manifest needs a nonempty samples array')
        sheet_rows, seen = [], set()
        for row in rows:
            report, images = review(row, args.manifest.parent, args.near_black, args.band_fill)
            if report['id'] in seen:
                raise ValueError('duplicate sample id: ' + report['id'])
            seen.add(report['id'])
            print(json.dumps(report, ensure_ascii=False))
            if args.sheet and images and len(sheet_rows) < args.sheet_limit:
                sheet_rows.append(sheet_row(images, report['id'], report['intent'], Image, ImageDraw))
        if args.sheet and sheet_rows:
            width, height = sheet_rows[0].size
            sheet = Image.new('RGB', (width, height * len(sheet_rows)))
            for i, row in enumerate(sheet_rows):
                sheet.paste(row, (0, height * i))
            # Review attachments must not overwrite an existing capture or sheet.
            with args.sheet.open('xb') as output:
                sheet.save(output, format='PNG')
    except (OSError, ValueError, TypeError, KeyError) as error:
        print(f'{parser.prog}: {error}', file=sys.stderr)
        return 2
    return 0


if __name__ == '__main__':
    sys.exit(main())
