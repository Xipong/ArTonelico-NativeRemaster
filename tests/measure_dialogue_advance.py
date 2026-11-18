"""Measure the pink advance widget in matched 2560×1440 drawable captures."""
import argparse
import hashlib
from io import BytesIO
import json
from pathlib import Path
from typing import TypedDict
from zipfile import ZipFile

import numpy as np
from PIL import Image


class Bounds(TypedDict):
    sha256: str
    x: int
    y: int
    width: int
    height: int
    right_inset: int


def measure(path: Path, right: int) -> tuple[Bounds, np.ndarray]:
    with ZipFile(path) as archive:
        png = archive.read('9000.png')
    with Image.open(BytesIO(png)) as image:
        if image.size != (2560, 1440):
            raise ValueError(f'{path}: expected 2560×1440, got {image.size}')
        pixels = np.array(image.convert('RGB'))
    r, g, b = pixels[1170:1410, right-300:right-10].astype(np.int16).transpose(2, 0, 1)
    ys, xs = np.nonzero((r > 110) & (r-g > 30) & (b-g > 33) & (abs(b-r) < 85))
    if not len(xs):
        raise ValueError(f'{path}: advance widget not found')
    x0, x1, y0, y1 = int(xs.min()), int(xs.max()), int(ys.min()), int(ys.max())
    return Bounds(sha256=hashlib.sha256(png).hexdigest(), x=x0+right-300, y=y0+1170,
                  width=x1-x0+1, height=y1-y0+1, right_inset=299-x1), pixels


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for label in ('classic', 'wide_before'):
        parser.add_argument(label, type=Path)
    parser.add_argument('wide_after', type=Path, nargs='?')
    args = parser.parse_args()
    classic, _ = measure(args.classic, 2240)
    before, old = measure(args.wide_before, 2560)
    report: dict[str, Bounds | int] = {'classic': classic, 'wide_before': before}
    if not args.wide_after:
        print(json.dumps(report, indent=2))
        return
    after, new = measure(args.wide_after, 2560)
    changed = np.any(old != new, axis=2)
    count = int(changed.sum())
    # Union of both packet footprints plus four pixels for the resolve
    # and fixed-point raster edges. Endpoints are drawable-local.
    inside = int(changed[1233:1367, 2324:2486].sum())
    report.update(wide_after=after, changed_pixels=count, outside_widget=count-inside)
    print(json.dumps(report, indent=2))
    for dimension in ('y', 'width', 'height', 'right_inset'):
        if abs(after[dimension] - classic[dimension]) > 4:
            parser.exit(1, f'{dimension}: fixed wide differs from classic by over 4 pixels\n')
    if not count or count != inside:
        parser.exit(1, 'expected a nonempty pixel delta confined to the advance-widget footprints\n')


if __name__ == '__main__':
    main()
