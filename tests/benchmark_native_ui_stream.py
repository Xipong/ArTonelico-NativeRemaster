#!/usr/bin/env python3
"""Reproducible native UI encoder cost and upload sizes, without gameplay claims.

System labels/geometry use production line/paint with the bundled Mplus outline
rasterized by FreeType, not Windows GDI. Caption cases are expressly proxies:
the private production Rodin OTF is unavailable, so the bundled PT Serif Caption
font supplies a representative label at real 154x32 and padded 432x268 extents.
"""
from pathlib import Path
import argparse
import hashlib
import json
import os
import shlex
import struct
import subprocess

from PIL import Image, ImageDraw, ImageFont, __version__ as pillow_version

ROOT = Path(__file__).resolve().parents[1]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--work-dir', type=Path, required=True)
    parser.add_argument('--fonts-dir', type=Path, default=ROOT / 'assets/fonts')
    args = parser.parse_args()
    work = args.work_dir.resolve()
    work.mkdir(parents=True, exist_ok=True)
    mplus = args.fonts_dir / 'mplusrounded1c/MPLUSRounded1c-Medium.ttf'
    caption = args.fonts_dir / 'ptserifcaption/PT_Serif-Caption-Web-Regular.ttf'
    scalars = [*range(32, 127), *range(0x410, 0x450), 0x401, 0x451]
    font = ImageFont.truetype(str(mplus), 20)
    atlas = bytearray(struct.pack('<I', len(scalars)))
    for scalar in scalars:
        tile = Image.new('L', (24, 24))
        ImageDraw.Draw(tile).text((1, 19), chr(scalar), font=font, anchor='ls', fill=255)
        alpha = [(v * 15 + 127) // 255 for v in tile.tobytes()]
        packed = bytes(alpha[i] | alpha[i + 1] << 4 for i in range(0, len(alpha), 2))
        atlas.extend(struct.pack('<II', scalar, max(1, round(font.getlength(chr(scalar))))))
        atlas.extend(packed)
    atlas_path = work / 'mplus-freetype-alpha4.bin'
    atlas_path.write_bytes(atlas)
    binary = work / 'native-ui-stream-bench'
    command = [*shlex.split(os.environ.get('CXX', 'g++')), '-std=c++20', '-O2', '-DNDEBUG',
               '-I' + str(ROOT / 'native'), str(ROOT / 'tests/native_ui_stream_bench.cpp'), '-o', str(binary)]
    subprocess.run(command, check=True, capture_output=True, text=True, timeout=90)
    sha = lambda p: hashlib.sha256(p.read_bytes()).hexdigest()
    bound = {str(p): sha(p) for p in (mplus, caption, ROOT / 'native/at1_native_ui.hpp',
             ROOT / 'native/at1_text_renderer.hpp',
             ROOT / 'tests/native_ui_stream_bench.cpp', Path(__file__))}
    report = {'scope': __doc__, 'pillow': pillow_version, 'freetype': ImageFont.core.freetype2_version,
              'sources': bound, 'compiler': command, 'measurements': []}
    cpuinfo = Path('/proc/cpuinfo')
    if cpuinfo.exists():
        report['cpu'] = next((line.split(':', 1)[1].strip() for line in cpuinfo.read_text().splitlines()
                              if line.startswith('model name')), 'unknown')
    for density in (1, 2, 4):
        jobs = [('system_page', 'atlas', atlas_path, 432, 268)]
        font = ImageFont.truetype(str(caption), 24 * density)
        title = Image.new('RGBA', (154 * density, 32 * density))
        ImageDraw.Draw(title).text((77 * density, 16 * density), 'Справка', font=font, anchor='mm',
                                  fill=(81, 96, 131, 255), stroke_width=density, stroke_fill=(212, 220, 243, 255))
        for name, width, height in (('caption_proxy', 154, 32), ('caption_proxy_padded', 432, 268)):
            image = Image.new('RGBA', (width * density, height * density))
            image.paste(title, (0, 0))
            raw = bytearray(image.tobytes())
            raw[3::4] = bytes((a * 128 + 127) // 255 for a in raw[3::4])
            path = work / f'{name}-{density}.rgba'
            path.write_bytes(raw)
            jobs.append((name, 'rgba', path, width, height))
        for name, kind, path, width, height in jobs:
            run = subprocess.run([str(binary), kind, str(path), str(width), str(height), str(density)],
                                 check=True, capture_output=True, text=True, timeout=90)
            row = json.loads(run.stdout)
            row.update(workload=name, input_sha256=sha(path),
                       payload_ratio=row['stream_bytes'] / row['dense_bytes'],
                       dispatch_ratio=row['active_pixels'] / row['logical_pixels'])
            report['measurements'].append(row)
            print(json.dumps(row), flush=True)
    report['inputs_unchanged'] = all(sha(Path(p)) == digest for p, digest in bound.items())
    if not report['inputs_unchanged']:
        raise RuntimeError('benchmark sources changed during measurement')
    output = work / 'native-ui-stream-benchmark.json'
    output.write_text(json.dumps(report, indent=2, ensure_ascii=False) + '\n')
    print('Report:', output)


if __name__ == '__main__':
    main()
