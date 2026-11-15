#!/usr/bin/env python3
"""Private AT1 typography specimen; never patches the game or installs a font.

Pillow/FreeType is a visual proposal, not proof of GDI or Proton equivalence.
All original-derived outputs require an explicit private output directory.
"""
from __future__ import annotations

import argparse
import hashlib
import json
from pathlib import Path
import struct

from PIL import Image, ImageDraw, ImageFont
from fontTools.ttLib import TTFont

RUSSIAN = ''.join(chr(c) for c in range(0x410, 0x450)) + 'Ёё'
JAPANESE = '親父ー！！ライナーだめだ、開かない。完全に封鎖されてる。'
PUNCTUATION = ' .,!?…:;—–-«»„“”()[]/0123456789'
# Presentation-only proposal; never rewrites the author's Unicode overlay.
LEGACY_MAP = {
    ' ': '\u3000', '.': '．', ',': '，', '!': '！', '?': '？', ':': '：', ';': '；',
    '-': '―', '–': '―', '—': '―', '…': '…',
    '«': '“', '»': '”', '„': '“', '“': '“', '”': '”',
    '(': '（', ')': '）', '[': '［', ']': '］', '/': '／',
    **{str(i): chr(0xff10 + i) for i in range(10)},
}
BG = (19, 22, 34)
INK = (246, 244, 235)
GOLD = (217, 185, 124)


def sha(path: Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


def glyph_tile(font: ImageFont.FreeTypeFont, char: str, baseline: int = 20):
    """Center ink horizontally, fixed baseline; reject clipping BEFORE cropping.

    anchor=ls: origin is the left-side baseline. Native GDI must use its own
    actual black-box metrics, not FreeType's bearing or ascender as baseline.
    """
    bounds = font.getbbox(char, anchor='ls')
    width = bounds[2] - bounds[0]
    x = (24 - width) // 2 - bounds[0]
    placed = (x + bounds[0], baseline + bounds[1], x + bounds[2], baseline + bounds[3])
    if char != ' ' and (placed[0] < 0 or placed[1] < 0 or placed[2] > 24 or placed[3] > 24):
        raise ValueError(f'{char!r} clips 24x24 at {placed}')
    tile = Image.new('L', (24, 24))
    ImageDraw.Draw(tile).text((x, baseline), char, font=font, fill=255, anchor='ls')
    # Match the game's 16-level/4-bpp coverage. This is NOT LCD subpixel AA.
    tile = tile.point(lambda p: ((p * 15 + 127) // 255) * 17)
    return tile, placed


def line(font, text, baseline=20):
    image = Image.new('L', (24 * len(text), 24))
    for i, char in enumerate(text):
        tile, _ = glyph_tile(font, char, baseline)
        image.paste(tile, (24 * i, 0))
    return image


def paint_mask(image, mask, position, color=INK):
    image.paste(color, position, mask)


def original_bank(elf_path: Path):
    data = elf_path.read_bytes()
    expected = '2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15'
    if hashlib.sha256(data).hexdigest() != expected:
        raise ValueError('Not the bound Japanese retail ELF')
    lookup = data[0x545ef0:0x545ef0 + 4558]
    bank = {}
    for i in range(0, len(lookup), 2):
        code = lookup[i:i + 2].decode('cp932')
        raw = data[0x5470c0 + (i // 2) * 288:0x5470c0 + (i // 2 + 1) * 288]
        tile = Image.new('L', (24, 24))
        tile.putdata([((b >> shift) & 15) * 17 for b in raw for shift in (0, 4)])
        bank[code] = tile
    return bank


def source_line(bank, text):
    image = Image.new('L', (24 * len(text), 24))
    for i, char in enumerate(text):
        if char not in bank:
            raise ValueError(f'Original FontList has no {char!r}')
        image.paste(bank[char], (24 * i, 0))
    return image


def legacy_line(font, text, bank, baseline=20):
    """Candidate Russian + original punctuation; layout remains fixed-24."""
    image = Image.new('L', (24 * len(text), 24))
    for i, char in enumerate(text):
        mapped = LEGACY_MAP.get(char, char)
        tile = glyph_tile(font, char, baseline)[0] if char in RUSSIAN else bank[mapped]
        image.paste(tile, (24 * i, 0))
    return image


def font_report(path: Path, em: int, baseline: int, weight: int | None = None):
    sfnt = TTFont(path)
    cmap = sfnt.getBestCmap()
    missing = [c for c in RUSSIAN if ord(c) not in cmap]
    if missing:
        raise ValueError(f'Missing Russian letters: {missing}')
    font = ImageFont.truetype(str(path), em)
    if weight is not None and 'fvar' in sfnt:
        font.set_variation_by_axes([weight if a.axisTag == 'wght' else a.defaultValue for a in sfnt['fvar'].axes])
    tiles = [glyph_tile(font, c, baseline)[0] for c in RUSSIAN]
    if any(t.getbbox() is None for t in tiles) or len({t.tobytes() for t in tiles}) != 66:
        raise ValueError('Empty or duplicate Russian tiles')
    bounds = [glyph_tile(font, c, baseline)[1] for c in RUSSIAN]
    return font, {
        'file': str(path), 'sha256': sha(path),
        'family_name_id_1': sfnt['name'].getDebugName(1),
        'typographic_family_name_id_16': sfnt['name'].getDebugName(16),
        'full_name': sfnt['name'].getDebugName(4),
        'version': sfnt['name'].getDebugName(5),
        'em_height_px': em, 'baseline_from_tile_top_px': baseline,
        'weight': weight or sfnt['OS/2'].usWeightClass,
        'russian_letters': len(tiles), 'distinct_nonempty_tiles': len({t.tobytes() for t in tiles}),
        'russian_ink_union': [min(b[0] for b in bounds), min(b[1] for b in bounds), max(b[2] for b in bounds), max(b[3] for b in bounds)],
        'japanese_sample_missing': sorted({c for c in JAPANESE if ord(c) not in cmap}),
        'punctuation_missing': [c for c in PUNCTUATION if ord(c) not in cmap],
        'rasterizer': 'Pillow/FreeType grayscale quantized to 4bpp; fixed 24px advance; not live game',
        'glyph_bounds': {c: list(b) for c, b in zip(RUSSIAN, bounds)},
    }


def decode_tm2(path: Path):
    """Bounded preview of the project's already-extracted linear indexed TIM2.

    No game asset is modified. CLUT bank 0 only; other CLUT semantics unknown.
    """
    data = path.read_bytes()
    if data[:4] != b'TIM2' or struct.unpack_from('<H', data, 6)[0] != 1:
        raise ValueError(f'Unsupported TIM2: {path}')
    total, clut_size, image_size, header_size, colors = struct.unpack_from('<IIIHH', data, 16)
    image_type = data[35]
    width, height = struct.unpack_from('<HH', data, 36)
    if image_type != 4 or image_size != width * height // 2 or colors < 16 or 16 + total > len(data):
        raise ValueError('Unsupported indexed TIM2 layout')
    start = 16 + header_size
    raw, clut = data[start:start + image_size], data[start + image_size:start + image_size + clut_size]
    palette = [tuple(clut[i:i + 3]) + (min(255, clut[i + 3] * 2),) for i in range(0, 64, 4)]
    image = Image.new('RGBA', (width, height))
    image.putdata([palette[(b >> shift) & 15] for b in raw for shift in (0, 4)])
    return image


def deck_view(screenshot, font, name, baseline, bank, annotation_font):
    canvas = Image.new('RGB', (1280, 800), (5, 7, 13))
    scale = min(1280 / screenshot.width, 800 / screenshot.height)
    size = tuple(round(d * scale) for d in screenshot.size)
    canvas.paste(screenshot.resize(size, Image.Resampling.NEAREST), ((1280 - size[0]) // 2, 0))
    draw = ImageDraw.Draw(canvas)
    draw.rounded_rectangle((55, 24, 1225, 95), radius=9, fill=(12, 16, 27), outline=GOLD, width=2)
    draw.text((76, 35), name, font=annotation_font, fill=GOLD)
    draw.text((76, 66), '1280x800 STATIC COMPOSITE / NOT A GAME CAPTURE / 24px FIXED ADVANCE', font=ImageFont.load_default(), fill=INK)
    # Opaque proposal panel. Original dialogue at left stays untouched for reference.
    draw.rounded_rectangle((380, 420, 1225, 743), radius=12, fill=(19, 21, 34), outline=(121, 143, 163), width=3)
    draw.text((405, 438), 'RU candidate + original punctuation / fixed-24 -> uniform 1.75x', font=ImageFont.load_default(), fill=GOLD)
    for row, text in enumerate(['Папа! Ты слышишь?', 'Дверь заперта.', 'Ёж, йод — всё тут.']):
        mask = legacy_line(font, text, bank, baseline)
        size = (round(mask.width * 1.75), round(mask.height * 1.75))
        # Uniform scale: no width squeezing or proportional advances.
        mask = mask.resize(size, Image.Resampling.NEAREST)
        paint_mask(canvas, mask, (405, 474 + row * 62))
    draw.text((405, 675), 'JA original bank, unchanged:', font=ImageFont.load_default(), fill=GOLD)
    paint_mask(canvas, source_line(bank, '親父ー！！'), (405, 699))
    return canvas


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--font', action='append', required=True, help='LABEL|TTF|EM|BASELINE|WEIGHT (3 candidates)')
    parser.add_argument('--elf', type=Path, required=True)
    parser.add_argument('--screenshot', type=Path, required=True)
    parser.add_argument('--tm2-dir', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True, help='Private output directory; outputs contain game imagery')
    args = parser.parse_args()
    candidates = []
    for item in args.font:
        label, path, em, baseline, weight = item.split('|')
        font, report = font_report(Path(path), int(em), int(baseline), int(weight))
        candidates.append((label, font, report))
    if len(candidates) != 3:
        parser.error('Exactly 3 curated candidates are required')
    args.output.mkdir(parents=True, exist_ok=False)
    bank = original_bank(args.elf)
    screenshot = Image.open(args.screenshot).convert('RGB')
    label_font = ImageFont.truetype(str(Path(args.font[0].split('|')[1])), 18)
    small = ImageFont.load_default()
    sheet = Image.new('RGB', (1280, 1640), BG)
    draw = ImageDraw.Draw(sheet)
    draw.text((24, 15), 'Ar tonelico / source + 3 real 24x24 candidates', font=label_font, fill=GOLD)
    draw.text((24, 45), 'STATIC TYPOGRAPHY STUDY. Original JA preserved. No runtime / Steam Deck hardware claim.', font=small, fill=INK)
    sheet.paste(screenshot.crop((132, 163, 287, 245)).resize((310, 164), Image.Resampling.NEAREST), (24, 75))
    draw.text((355, 76), 'Original ELF bank / low nibble first / 4bpp / 2x:', font=small, fill=GOLD)
    source = source_line(bank, '親父ー！！ライナー')
    paint_mask(sheet, source.resize((source.width * 2, 48), Image.Resampling.NEAREST), (355, 101))
    atlas = decode_tm2(args.tm2_dir / 'FO_HGGBP.tm2').crop((0, 0, 256, 88))
    sheet.paste(atlas, (355, 166), atlas)
    hymm = decode_tm2(args.tm2_dir / 'HYM_U.tm2')
    sheet.paste(hymm.crop((0, 0, 256, 80)), (650, 166), hymm.crop((0, 0, 256, 80)))
    draw.text((930, 173), 'TIM2 Latin / Hymmnos', font=small, fill=GOLD)
    draw.text((930, 194), 'reference only; untouched', font=small, fill=INK)
    for col, (name, font, report) in enumerate(candidates):
        x = 24 + col * 420
        baseline = report['baseline_from_tile_top_px']
        draw.text((x, 270), name, font=label_font, fill=GOLD)
        draw.text((x, 299), f"em={report['em_height_px']}; baseline={baseline}; weight={report['weight']}", font=small, fill=INK)
        draw.text((x, 319), '66 Russian letters / actual 1x / 24px cell', font=small, fill=INK)
        for i, char in enumerate(RUSSIAN):
            gx, gy = x + (i % 11) * 34, 346 + (i // 11) * 29
            draw.rectangle((gx, gy, gx + 23, gy + 23), outline=(59, 67, 84))
            paint_mask(sheet, glyph_tile(font, char, baseline)[0], (gx, gy))
        draw.text((x, 535), 'Critical forms / 2x nearest:', font=small, fill=GOLD)
        mask = line(font, 'ЁёйДдЩщ', baseline)
        paint_mask(sheet, mask.resize((mask.width * 2, 48), Image.Resampling.NEAREST), (x, 556))
        draw.text((x, 616), 'Representative fixed-cell Russian / 1x:', font=small, fill=GOLD)
        for row, text in enumerate(['Папа! Ты здесь?', 'Дверь заперта.', '«Ёж, йод… всё!»']):
            paint_mask(sheet, line(font, text, baseline), (x, 638 + row * 30))
        draw.text((x, 736), 'JA same font:' if not report['japanese_sample_missing'] else 'JA: no coverage; preserve original bank', font=small, fill=GOLD)
        if not report['japanese_sample_missing']:
            paint_mask(sheet, line(font, '親父ー！！ライナー', baseline), (x, 759))
        else:
            paint_mask(sheet, source_line(bank, '親父ー！！ライナー'), (x, 759))
        deck = deck_view(screenshot, font, name, baseline, bank, label_font)
        deck.save(args.output / f'deck-{col + 1}.png')
    sheet.paste(Image.open(args.output / 'deck-1.png'), (0, 840))
    sheet.save(args.output / 'contact.png')
    # Retain exact bank examples separately, never in redistributable assets/fonts.
    source_line(bank, '親父ー！！ライナー').save(args.output / 'original-bank.png')
    (args.output / 'metrics.json').write_text(json.dumps({'candidates': [r for _, _, r in candidates], 'source_elf_sha256': sha(args.elf), 'source_screenshot_sha256': sha(args.screenshot), 'images_are_static_composites': True}, ensure_ascii=False, indent=2) + '\n', encoding='utf-8')
    print(json.dumps({'output': str(args.output), 'candidates': [{k: v for k, v in r.items() if k != 'glyph_bounds'} for _, _, r in candidates]}, ensure_ascii=False, indent=2))


if __name__ == '__main__':
    main()
