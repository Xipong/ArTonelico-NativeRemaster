#!/usr/bin/env python3
"""Compare native final drawables of AT_OP01, from original and whole-frame playback."""
import argparse
import hashlib
import io
import json
from pathlib import Path
import re
from zipfile import ZIP_DEFLATED, ZipFile

from PIL import Image, ImageChops


def compare(original, whole, target):
    with ZipFile(original) as control, ZipFile(whole) as candidate:
        reports = [json.loads(z.read('public-probe.json')) for z in (control, candidate)]
        base, changed = reports
        if (base['launcher_sha256'] != changed['launcher_sha256'] or
                any(r['private_launch']['child_exit_code'] != 0 for r in reports)):
            raise ValueError('need two normal game exits from the same executable')
        logs = [z.read('native.log').decode(errors='replace') for z in (control, candidate)]
        accepted = re.findall(r'^\[native-fmv\] record=35 picture=(\d+) qwc=72320 result=one-whole-draw$', logs[1], re.M)
        if len(accepted) < 4 or '[native-fmv]' in logs[0] or any('AT_OP01.SFD;1 -> found' not in t for t in logs):
            raise ValueError('need the real movie and native admission, not a comparison between two fallbacks')
        records = [{x['source_frame']:x for x in r['presented_frames']} for r in reports]
        common = sorted(records[0].keys() & records[1].keys())
        result = {'build': base['launcher_sha256'], 'native_admission_examples': list(map(int, accepted)),
                  'unpaired': sorted(records[0].keys() ^ records[1].keys()), 'black_frames': [], 'frames': [],
                  'scope': 'same source refresh on native Windows; no claim of physical scanout'}
        boxes = {'middle': (350,210,880,550), 'right': (780,105,1193,615)}
        # Retain only compact unfiltered comparison crops. Include every common
        # frame's RGB digest and difference bounds, even for failures.
        crops = {}
        for n in common:
            images = []
            for z, rec in zip((control, candidate), records):
                frame = rec[n]
                if frame['size'] != [1365, 767] or frame['viewport'] != [171, 0, 1022, 767]:
                    raise ValueError(f'unmatched 4:3 drawable at {n}')
                with Image.open(io.BytesIO(z.read(frame['file']))) as im:
                    images.append(im.convert('RGB'))
            if not images[0].getbbox() and not images[1].getbbox():
                result['black_frames'].append(n)
                continue
            delta = ImageChops.difference(*images)
            result['frames'].append({'source_frame': n, 'different_box': delta.getbbox(),
                'max_channel_delta': max(delta.tobytes()),
                'rgb_sha256': [hashlib.sha256(x.tobytes()).hexdigest() for x in images]})
            if len(result['frames']) <= 4:
                for mode, image in zip(('original', 'whole'), images):
                    for label, box in boxes.items():
                        out = io.BytesIO()
                        image.crop(box).save(out, 'PNG')
                        crops[f'{n:05}-{label}-{mode}.png'] = out.getvalue()
    result['distinct_original'] = len({x['rgb_sha256'][0] for x in result['frames']})
    result['exact'] = sum(x['different_box'] is None for x in result['frames'])
    result['status'] = ('match' if result['distinct_original'] >= 3 and result['exact'] == len(result['frames'])
                        else 'different-or-insufficient')
    with ZipFile(target, 'x', ZIP_DEFLATED) as output:
        output.writestr('comparison.json', json.dumps(result, indent=2)+'\n')
        for name, data in crops.items():
            output.writestr(name, data)
    with ZipFile(target) as check:
        if check.testzip() is not None:
            raise ValueError('invalid comparison archive')
    return result


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('original', type=Path)
    p.add_argument('whole', type=Path)
    p.add_argument('--output', required=True, type=Path)
    args = p.parse_args()
    result = compare(args.original, args.whole, args.output)
    print(json.dumps(result, indent=2))
    return 0 if result['status'] == 'match' else 2


if __name__ == '__main__':
    raise SystemExit(main())
