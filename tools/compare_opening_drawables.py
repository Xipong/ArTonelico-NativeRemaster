#!/usr/bin/env python3
"""Compare native final drawables of AT_OP01, from original and whole-frame playback."""
import argparse
import json
from pathlib import Path
import re

if __package__:
    from .capture_analysis import drawables
else:
    from capture_analysis import drawables

CROPS = {'middle': (350, 210, 880, 550), 'right': (780, 105, 1193, 615)}


def compare(original, whole, target):
    with drawables.open_pair(original, whole) as (control, candidate):
        accepted = re.findall(r'^\[native-fmv\] record=35 picture=(\d+) qwc=72320 result=one-whole-draw$',
                              candidate.log, re.M)
        if (len(accepted) < 4 or '[native-fmv]' in control.log or
                any('AT_OP01.SFD;1 -> found' not in c.log for c in (control, candidate))):
            raise ValueError('need the real movie and native admission, not a comparison between two fallbacks')
        common = sorted(control.frames.keys() & candidate.frames.keys())
        result = {'build': control.launcher_sha256, 'native_admission_examples': list(map(int, accepted)),
                  'unpaired': sorted(control.frames.keys() ^ candidate.frames.keys()), 'black_frames': [], 'frames': [],
                  'scope': 'same source refresh on native Windows; no claim of physical scanout'}
        crops = {}
        for n in common:
            images = [c.rgb(n, (1365, 767), (171, 0, 1022, 767)) for c in (control, candidate)]
            if not any(image.getbbox() for image in images):
                result['black_frames'].append(n)
                continue
            result['frames'].append({'source_frame': n, **drawables.difference(*images)})
            if len(result['frames']) <= 4:
                for mode, image in zip(('original', 'whole'), images):
                    for label, box in CROPS.items():
                        crops[f'{n:05}-{label}-{mode}.png'] = drawables.png(image.crop(box))
    result['distinct_original'] = len({x['rgb_sha256'][0] for x in result['frames']})
    result['exact'] = sum(x['different_box'] is None for x in result['frames'])
    result['status'] = ('match' if result['distinct_original'] >= 3 and result['exact'] == len(result['frames'])
                        else 'different-or-insufficient')
    drawables.write_comparison(target, result, crops.items())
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
