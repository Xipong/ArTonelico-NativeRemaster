"""Join application gaps to bounded owner history on PLAYER's monotonic clock."""

import argparse
from collections import defaultdict
from itertools import pairwise
import json
from pathlib import Path
import re

from runpy import run_path


TRIALS = run_path(str(Path(__file__).with_name('at1-compare-trials.py')))
HISTORY = re.compile(r'^\[at1-hitch-history\] windows=(\d+) windows_omitted=(\d+) active_omitted=(\d+) collected_until=(\d+)$')
WINDOW = re.compile(r'^\[at1-hitch-window\] id=(\d+) from=(\d+) through=(\d+) events=(\d+) omitted=(\d+) history_wrapped=(\d+)$')
EVENT = re.compile(r'^\[at1-hitch\] window=(\d+) phase=(\S+) route=(\S+) frame=(\d+) a=(\d+) b=(\d+) span=(\d+) begin=(\d+) end=(\d+)$')
TRIGGERS = {'ee-gap', 'original-ack-gap'}


def ns_to_ms(value):
    return round(value / 1_000_000, 4)


def analyze(root, window):
    run, native = TRIALS['read_native'](root)
    if run['exit_code']:
        raise ValueError(f'Failed PLAYER probe {root}')
    events = defaultdict(list)
    windows = {}
    acks = []
    history = None
    for line in native:
        ack = TRIALS['ACK'].fullmatch(line)
        window_row = WINDOW.fullmatch(line)
        event = EVENT.fullmatch(line)
        status = HISTORY.fullmatch(line)
        if ack:
            acks.append(tuple(map(int, ack.groups())))
        elif window_row:
            number, first, last, count, omitted, wrapped = map(int, window_row.groups())
            windows[number] = dict(begin_ns=first, end_ns=last, records=count, omitted=omitted, wrapped=bool(wrapped))
        elif event:
            number, phase, route, frame, a, b, span, begin, end = event.groups()
            events[int(number)].append(dict(phase=phase, route=route, frame=int(frame), a=int(a), b=int(b),
                                            span=int(span), begin_ns=int(begin), end_ns=int(end)))
        elif status:
            history = dict(zip(('windows', 'windows_omitted', 'active_omitted', 'collected_until'),
                               map(int, status.groups()), strict=True))
    if not acks or any(right[0] <= left[0] or right[1] <= left[1] for left, right in pairwise(acks)):
        raise ValueError(f'Missing or unordered source ACK stream in {root}')
    if not history or history['windows'] != len(windows):
        raise ValueError(f'Missing or incomplete owner history in {root}')
    frame_times = []
    with (root / 'game/out/frame-timing.txt').open() as stream:
        fields = next(stream).split()
        for line in stream:
            if line.strip():
                row = dict(zip(fields, line.split(), strict=True))
                frame_times.append(dict(frame=int(row.pop('frame')), **{key: float(value) for key, value in row.items()}))
    ack_gaps = [(right[0], ns_to_ms(right[1] - left[1]), right[0] - left[0] - 1) for left, right in pairwise(acks)]
    timeline = []
    for number, info in windows.items():
        records = events[number]
        if len(records) != info['records']:
            raise ValueError(f'Missing owner records in history window {number}')
        finished = {event['span'] for event in records if event['span'] and event['end_ns']}
        owner_spans = [event for event in records if event['phase'] not in TRIGGERS
                       and event['span'] and (event['end_ns'] or event['span'] not in finished)]
        triggers = []
        for trigger in (event for event in records if event['phase'] in TRIGGERS):
            begin, end = trigger['begin_ns'], trigger['end_ns']
            overlap = []
            for event in owner_spans:
                event_end = event['end_ns'] or end
                duration = min(event_end, end) - max(event['begin_ns'], begin)
                if duration >= 1_000_000:
                    overlap.append({**event, 'overlap_ms': ns_to_ms(duration)})
            triggers.append({**trigger, 'duration_ms': ns_to_ms(end - begin),
                             'intersecting_owner_spans': sorted(overlap, key=lambda event: -event['overlap_ms'])})
        timeline.append({'window': number, **info, 'triggers': triggers})
    first, last = window
    return {
        'player_sha256': run['runner_sha256'], 'history': history,
        'ee_wall_ms': TRIALS['distribution']([row['wall_ms'] for row in frame_times]),
        'ee_wall_ms_selected': TRIALS['distribution']([row['wall_ms'] for row in frame_times if first <= row['frame'] <= last]),
        'ee_selected_longest': sorted((row for row in frame_times if first <= row['frame'] <= last),
                                     key=lambda row: -row['wall_ms'])[:6],
        'ee_intervals_over_30_ms': [row for row in frame_times if row['wall_ms'] > 30],
        'application_ack_ms': TRIALS['distribution']([gap for _, gap, _ in ack_gaps]),
        'application_ack_ms_selected': TRIALS['distribution']([gap for frame, gap, _ in ack_gaps if first <= frame <= last]),
        'application_ack_selected_longest': sorted((row for row in ack_gaps if first <= row[0] <= last),
                                                  key=lambda row: -row[1])[:6],
        'application_ack_intervals_over_30_ms': [row for row in ack_gaps if row[1] > 30],
        'source_id_gaps': [row for row in ack_gaps if row[2]],
        'windows': timeline,
    }


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('capture_dir', type=Path)
    parser.add_argument('--window', nargs=2, type=int, default=(27300, 27400))
    args = parser.parse_args()
    print(json.dumps(analyze(args.capture_dir, args.window), indent=2))
