"""Attribute Vulkan layer calls to PLAYER acquire brackets on the QPC clock."""

import argparse
from bisect import bisect_left, bisect_right
from collections import defaultdict
from csv import DictReader
import json
from pathlib import Path
import runpy


display_tools = runpy.run_path(str(Path(__file__).with_name('at1-compare-trials.py')))
TAIL = display_tools['TAIL']
CLOCK = display_tools['CLOCK']
distribution = display_tools['distribution']


def analyze(root, window):
    run, native = display_tools['read_native'](root)
    with (root / 'wsi.csv').open(newline='', encoding='utf-8-sig') as file:
        calls = sorted((int(row['begin_qpc']), int(row['end_qpc']), int(row['tid']), row['api'])
                       for row in DictReader(file))
    if not calls or run['private_launch']['qpc_frequency_hz'] != 10_000_000:
        raise ValueError('Expected Vulkan call records and a verified 10 MHz QPC')
    starts = [call[0] for call in calls]
    result = defaultdict(list)
    withheld = []
    source_receipts = []
    deadlines = {}
    for line in native:
        clock = CLOCK.fullmatch(line)
        if clock:
            deadlines[int(clock[1])] = int(clock[3])
    for line in native:
        event = TAIL.fullmatch(line)
        if not event or not window[0] <= int(event[2]) <= window[1]:
            continue
        kind, frame, a, b, start, end = event.groups()
        if kind == 'scene-only':
            withheld.append((int(frame), int(start) // 100))
        elif kind == 'submission-index':
            source_receipts.append((int(frame), int(a), int(b)))
        elif kind == 'acquire':
            deadline = deadlines.get(int(frame))
            if deadline:
                result['acquire_begin_minus_source_deadline_ms'].append((int(start)-deadline)/1_000_000)
                result['acquire_end_minus_source_deadline_ms'].append((int(end)-deadline)/1_000_000)
                result['acquire_ms_after_source_deadline'].append(max(0, int(end)-max(int(start), deadline))/1_000_000)
            lo, hi = bisect_left(starts, (int(start) + 99) // 100), bisect_right(starts, int(end) // 100)
            selected = [call for call in calls[lo:hi] if call[1] <= int(end) // 100]
            acquire = [call for call in selected if call[3] == 'vkAcquireNextImageKHR']
            if len(acquire) != 1:
                result['unjoined_acquire_bracket'].append(int(frame))
                continue
            entered, returned, tid, _ = acquire[0]
            result['acquire_api_ms'].append((returned-entered)/10_000)
            result['acquire_envelope_ms'].append((int(end)-int(start))/1_000_000)
            waits = [call for call in selected if call[2] == tid and call[3] == 'vkWaitForFences']
            result['fence_before_acquire_ms'].append(sum(y-x for x,y,*_ in waits if y <= entered)/10_000)
            result['fence_after_acquire_ms'].append(sum(y-x for x,y,*_ in waits if x >= returned)/10_000)

    scoped_calls = {}
    if withheld:
        lo = min(tick for _, tick in withheld)
        hi = max(tick for _, tick in withheld)
        for api in ('vkAcquireNextImageKHR','vkQueuePresentKHR'):
            scoped_calls[api] = sum(call[3] == api and lo <= call[0] <= hi for call in calls)
    early = [ms for ms in result['acquire_begin_minus_source_deadline_ms'] if ms < 0]
    return {'sha256':run['runner_sha256'], 'scene_only_frames':[frame for frame, _ in withheld],
            'scene_only_scoped_calls':scoped_calls, 'scoped_submission_count':len(source_receipts),
            'acquire_before_source_deadline':len(early), 'max_acquire_lead_ms':round(-min(early),4) if early else 0,
            'unjoined_acquire_brackets':result.pop('unjoined_acquire_bracket', []),
            'timings_ms':{key:distribution(samples) for key,samples in result.items()}}


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('capture_dirs', type=Path, nargs='+')
    parser.add_argument('--window', nargs=2, type=int, default=(1420, 1533))
    args = parser.parse_args()
    print(json.dumps({str(root):analyze(root,args.window) for root in args.capture_dirs},indent=2))
