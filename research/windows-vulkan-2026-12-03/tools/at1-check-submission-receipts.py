"""Count HAL IDs between recorded scene and presentation submissions."""

import argparse
from collections import Counter, defaultdict
import json
from pathlib import Path
from runpy import run_path


METHOD = run_path(str(Path(__file__).with_name('at1-compare-trials.py')))


def summarize(root, first, last):
    report, lines = METHOD['read_native'](root)
    events = defaultdict(list)
    for line in lines:
        tail = METHOD['TAIL'].fullmatch(line)
        if not tail or tail[1] != 'submission-index':
            continue
        frame, index, epoch, start, _ = map(int, tail.groups()[1:])
        if first <= frame <= last:
            events[frame].append((start, index, epoch))
    gaps = Counter()
    for frame in range(first, last + 1):
        ordered = sorted(events[frame])
        if len(ordered) != 2 or ordered[0][2] != ordered[1][2]:
            raise ValueError(f'Cannot identify this source and presentation pair in {root}: {frame}')
        difference = ordered[1][1] - ordered[0][1] - 1
        if difference < 0:
            raise ValueError(f'Unordered HAL receipts in {root}: {frame}')
        gaps[difference] += 1
    return {'player_sha256': report['runner_sha256'], 'source_count': last - first + 1,
            'internal_submission_count_histogram': dict(sorted(gaps.items())),
            'disabled_receipt': '[gpu] qualification: window GPU time readback disabled' in lines}


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('capture_dirs', type=Path, nargs='+')
    parser.add_argument('--window', nargs=2, type=int, default=(1420, 1533))
    args = parser.parse_args()
    print(json.dumps({str(root): summarize(root, *args.window) for root in args.capture_dirs}, indent=2))
