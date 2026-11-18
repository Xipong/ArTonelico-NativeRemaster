"""Compare the first battle's status card on actual QHD drawable captures.

Usage: python tests/measure_battle_status.py CLASSIC.zip OLD_WIDE.zip NEW_WIDE.zip
Each input contains 27999.png from the same source frame and pad route.
"""
import argparse
import io
import json
from pathlib import Path
from zipfile import ZipFile

import numpy as np
from PIL import Image


def measure(path, right):
    with ZipFile(path) as archive, Image.open(io.BytesIO(archive.read('27999.png'))) as image:
        if image.size != (2560, 1440):
            raise ValueError(f'{path}: expected a final 2560x1440 drawable, got {image.size}')
        rgb = image.convert('RGB')
        scan = np.array(rgb.crop((right-600, 1190, right, 1260)), dtype=float)
        strengths = np.abs(np.diff(scan, axis=1)).mean(axis=(0, 2))
        distances = [599-int(x) for x in np.argsort(-strengths)[:10]]
        interior = np.array(rgb.crop((right-390, 1170, right-54, 1260)).convert('L'), dtype=float)
        return distances, interior.ravel()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for key in ('classic', 'old_wide', 'new_wide'):
        parser.add_argument(key, type=Path)
    args = parser.parse_args()
    classic_edges, classic = measure(args.classic, 2240)
    _, old = measure(args.old_wide, 2560)
    edges, new = measure(args.new_wide, 2560)
    before, after = (float(np.corrcoef(classic, v)[0, 1]) for v in (old, new))
    if not all(x in classic_edges for x in (99, 399)):
        raise ValueError('wrong classic frame: reference panel edges not found')
    ok = after > 0.9 and all(min(abs(x-edge) for edge in edges) <= 2 for x in (99, 399))
    print(json.dumps(dict(frame=27999, before=before, after=after, right_distances=edges, passed=ok)))
    return 0 if ok else 1


if __name__ == '__main__':
    raise SystemExit(main())
