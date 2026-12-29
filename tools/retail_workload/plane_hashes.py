#!/usr/bin/env python3
"""Hash the actual RGBA8, R32 and D32 words from a physical-plane QA capture."""
import argparse
import hashlib
import json
from pathlib import Path
import struct
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from native_state_layout import CURRENT_STATE_VERSION


def inspect(path):
    with path.open('rb') as source:
        def read(n):
            data = source.read(n)
            if len(data) != n:
                raise ValueError('truncated physical plane capture')
            return data

        def fields(fmt):
            record = struct.Struct('<' + fmt)
            return record.unpack(read(record.size))

        def plane(pixels, *, allow_uniform=False):
            count, = fields('I')
            if count != pixels and not (allow_uniform and count == 1):
                raise ValueError(f'expected {pixels} physical texels, found {count}')
            # Hash the original physical words, including signed zeros and
            # NaN payloads, with at most one MiB of repeated D32 in memory.
            chunk = min(pixels, 1 << 18)
            repeated = memoryview(read(4) * chunk) if count != pixels else None
            digest = hashlib.sha256()
            remaining = pixels * 4
            while remaining:
                size = min(remaining, chunk * 4)
                digest.update(repeated[:size] if repeated is not None else read(size))
                remaining -= size
            return digest.hexdigest()

        magic, version, frame, section, count = fields('8sIQ8sI')
        if magic != b'QAPLANES' or version != CURRENT_STATE_VERSION or not frame or section != b'surfaces' or not 0 < count <= 8192:
            raise ValueError('unsupported physical plane capture')
        bindings = [fields('QQIIIIB') for _ in range(count)]
        if fields('I') != (count,):
            raise ValueError('missing surface owners')
        colors, depths = {}, {}
        for color, depth, cf, zf, lw, lh, chart in bindings:
            c, z, w, h, source_w, source_h, scale, x_scale, exact, wide = fields('QQIIIIIfII')
            if ((c, z, source_w, source_h) != (color, depth, lw, lh) or not color or not depth or color in colors
                    or not 0 < w <= 16384 or not 0 < h <= 16384 or not 0 < scale <= 16
                    or not 0 < x_scale < float('inf') or max(chart, exact, wide) > 1):
                raise ValueError('invalid surface owner or geometry')
            colors[color] = dict(width=w, height=h, logical=[lw, lh], scale=scale, x_scale=x_scale, chart=chart,
                                 exact=exact, wide=wide, color_format=cf, depth_format=zf, depth_owner=depth,
                                 rgba8=plane(w * h))
            if depth not in depths:
                depths[depth] = dict(width=w, height=h, r32=plane(w * h), d32=plane(w * h, allow_uniform=True))
            if (w, h) != (depths[depth]['width'], depths[depth]['height']):
                raise ValueError('shared depth dimensions disagree')
        if read(8) != b'end\0\0\0\0\0' or source.read(1):
            raise ValueError('unexpected data following physical planes')
        return dict(frame=frame, colors=colors, depths=depths)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('baseline', type=Path)
    parser.add_argument('candidate', type=Path, nargs='?')
    args = parser.parse_args()
    result = inspect(args.baseline)
    print(json.dumps(result, indent=2, sort_keys=True))
    if args.candidate and inspect(args.candidate) != result:
        raise SystemExit('physical planes or their source metadata differ')
