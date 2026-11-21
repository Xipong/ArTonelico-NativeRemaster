#!/usr/bin/env python3
"""Compare matched title animation drawables from the same player executable."""
import argparse
from itertools import chain
import json
from pathlib import Path
import re

if __package__:
    from .capture_analysis import drawables
else:
    from capture_analysis import drawables

CROPS = {'left': (250, 550, 780, 780), 'right': (1210, 750, 1665, 970),
         'logo': (565, 330, 1355, 850)}
MOTION_CROPS = ('left', 'right')


def resident_title_uploads(log, content_misses):
    rows = re.findall(r'^\[native-title-io\] material=(\d+) host_uploads=(\d+) resident_fills=(\d+) resident_reads=(\d+)$', log, re.M)
    material = [dict(zip(('id', 'host_uploads', 'resident_fills', 'resident_reads'), map(int, row))) for row in rows]
    if (not 1 <= content_misses <= 16 or len(material) != content_misses or
            len({row['id'] for row in material}) != len(material) or
            any(row['host_uploads'] != 1 or row['resident_fills'] != 1 for row in material) or
            not any(row['resident_reads'] for row in material)):
        raise ValueError('title cache witness missing or pixels uploaded repeatedly')
    return material


def motion_members(sequences, matched):
    durations = [round((b - a) * 1000 / 60) for a, b in zip(matched, matched[1:])] + [17]
    for (mode, name), sequence in sequences.items():
        yield f'{name}-{mode}-motion.png', drawables.png(
            sequence[0], save_all=True, append_images=sequence[1:], loop=0, duration=durations)


def compare(original, current, requested, target):
    stills = {}
    sequences = {(mode, name): [] for mode in ('original', 'current') for name in MOTION_CROPS}
    with drawables.open_pair(original, current) as (old, new):
        bypass = 'QA uses the original strip producer'
        if bypass not in old.log or bypass in new.log:
            raise ValueError('missing original-only bypass evidence')
        counts = re.search(r'\[native-title\] admitted_one=(\d+) admitted_two=(\d+) admitted_direct=(\d+) layers=(\d+) content_hits=(\d+) content_misses=(\d+)', new.log)
        if not counts or int(counts[2]) < len(requested):
            raise ValueError('current run did not render sufficiently many whole-layer frames')
        common = old.frames.keys() & new.frames.keys()
        matched = [n for n in requested if n in common]
        if len(matched) < 24:
            raise ValueError('insufficient matched, visibly changing title frames')
        representative = {matched[0], matched[len(matched) // 2], matched[-1]}
        report = {'launcher_sha256': old.launcher_sha256, 'admissions': list(map(int, counts.groups())),
                  'resident_title_uploads': resident_title_uploads(new.log, int(counts[6])),
                  'range': [requested[0], requested[-1]], 'step': requested.step, 'requested': len(requested),
                  'frames': [], 'missing': [n for n in requested if n not in common], 'crops': CROPS,
                  'scope': 'exact live EE samples, not physical scanout; crops 1:1, no resampling'}
        for n in matched:
            displays = [c.rgb(n, (1920, 1080), (240, 0, 1440, 1080)) for c in (old, new)]
            report['frames'].append({'frame': n, **drawables.difference(*displays)})
            # The logo is only exported as a still. Don't retain or even crop it
            # for the other frames of the two animation sequences.
            for mode, display in zip(('original', 'current'), displays):
                for name in CROPS if n in representative else MOTION_CROPS:
                    crop = display.crop(CROPS[name])
                    if name in MOTION_CROPS:
                        sequences[mode, name].append(crop)
                    if n in representative:
                        stills[f'{n:05}-{name}-{mode}.png'] = drawables.png(crop)
    frames = report['frames']
    report['distinct_original_frames'] = len({r['rgb_sha256'][0] for r in frames})
    report['exact_frames'] = sum(r['different_box'] is None for r in frames)
    if report['distinct_original_frames'] < 8:
        raise ValueError('insufficient matched, visibly changing title frames')
    drawables.write_comparison(target, report, chain(stills.items(), motion_members(sequences, matched)),
                               expected_count=23)
    return report


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('original', type=Path)
    parser.add_argument('current', type=Path)
    parser.add_argument('--first', type=int, required=True)
    parser.add_argument('--last', type=int, required=True)
    parser.add_argument('--step', type=int, default=1, help='capture interval in EE refreshes')
    parser.add_argument('--output', type=Path, required=True)
    opt = parser.parse_args()
    if not 1 <= opt.first <= opt.last or opt.last - opt.first < 29:
        parser.error('include at least one 30-refresh title animation cycle')
    if opt.step < 1 or (opt.last - opt.first) % opt.step:
        parser.error('step must be positive and land on the last refresh')
    requested = range(opt.first, opt.last + 1, opt.step)
    if not 24 <= len(requested) <= 64:
        parser.error('request 24–64 samples within the native capture budget')
    report = compare(opt.original, opt.current, requested, opt.output)
    print(json.dumps({k: v for k, v in report.items() if k != 'frames'}, indent=2))


if __name__ == '__main__':
    main()
