"""Compare authored chevron strokes at a fixed right anchor, not just its envelope.

Input: matched frame 9000 QHD archive for classic, previous and candidate wide.
Output: PNG with native-size crops (no smoothing) and metrics for the pink artwork.
"""
import argparse
import io
import json
from pathlib import Path
import zipfile

import numpy as np
from PIL import Image, ImageDraw


def crop(path, right):
    with zipfile.ZipFile(path) as z, Image.open(io.BytesIO(z.read('9000.png'))) as im:
        if im.size != (2560, 1440):
            raise ValueError('expected matched QHD drawable')
        return im.convert('RGB').crop((right-186, 1228, right-66, 1368))


def ink(im):
    r, g, b = np.asarray(im, dtype=np.int16).transpose(2, 0, 1)
    # Colour mask excludes the green scene behind the arrow. Bright magenta
    # texels contain the outline highlights, interior slashes and diamond.
    pink = (r > 110) & (r-g > 30) & (b-g > 33) & (abs(b-r) < 85)
    return {'pink': pink, 'light': pink & (r >= 200)}


def compare(a, b):
    return {k: {'different_pixels': int((v ^ b[k]).sum()),
                'iou': float((v & b[k]).sum() / (v | b[k]).sum())}
            for k, v in a.items()}


def main():
    p = argparse.ArgumentParser(description=__doc__)
    for k in ('classic', 'previous', 'candidate', 'png'):
        p.add_argument(k, type=Path)
    a = p.parse_args()
    images = [crop(a.classic, 2240), crop(a.previous, 2560), crop(a.candidate, 2560)]
    masks = [ink(im) for im in images]
    if not all(int(m['light'].sum()) > 100 for m in masks):
        raise ValueError('no comparable highlights')
    old, new = (compare(masks[0], m) for m in masks[1:])
    print(json.dumps({'frame': 9000, 'previous': old, 'candidate': new}))
    sheet = Image.new('RGB', (3*240, 308), (29, 31, 35))
    d = ImageDraw.Draw(sheet)
    for i, (im, name) in enumerate(zip(images, ('Classic 4:3', 'Previous 16:9', 'New 16:9'))):
        d.text((i*240+8, 7), name+' | 2x nearest', fill='white')
        sheet.paste(im.resize((240, 280), Image.Resampling.NEAREST), (i*240, 28))
    sheet.save(a.png)
    return 0 if all(new[k]['iou'] > old[k]['iou'] for k in old) else 1


if __name__ == '__main__':
    raise SystemExit(main())
