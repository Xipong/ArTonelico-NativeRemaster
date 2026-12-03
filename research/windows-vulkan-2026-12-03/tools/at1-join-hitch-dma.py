"""Join named PLAYER queue and fence receipts to DxgKrnl DMA packets."""

import argparse
from bisect import bisect_left, bisect_right
from collections import defaultdict
from csv import DictReader
import json
from pathlib import Path
from runpy import run_path


PARSER = run_path(str(Path(__file__).with_name('at1-analyze-hitches.py')))
TRIALS = PARSER['TRIALS']
TICKS_PER_MS = 10_000


def ns_to_qpc_floor(ns):
    return ns // 100


def ns_to_qpc_ceil(ns):
    return (ns + 99) // 100


def join(root):
    run, native = TRIALS['read_native'](root)
    if run['exit_code'] or run['private_launch']['qpc_frequency_hz'] != 10_000_000:
        raise ValueError('Expected a complete 10 MHz QPC run')
    pid = run['private_launch']['pid']
    if 'lost_events=0 lost_buffers=0' not in (root / 'late-packets.stderr').read_text(encoding='utf-8-sig'):
        raise ValueError('DxgKrnl ETW lost events or did not report loss counters')
    with (root / 'late-packets.csv').open(newline='', encoding='utf-8-sig') as file:
        records = sorted(({name: int(value) for name, value in row.items()} for row in DictReader(file)),
                         key=lambda event: event['qpc'])
    if not records:
        raise ValueError('Empty DxgKrnl packet export')
    armed = [event for event in records if event['pid'] == pid and event['id'] == 178 and event['type'] == 0]
    submitted = [event['qpc'] for event in armed]
    kernel = defaultdict(list)
    for event in records:
        if event['id'] in (175, 176, 180) and event['context'] and event['sequence']:
            kernel[event['context'], event['sequence']].append(event)

    markers = defaultdict(list)
    submits = set()
    waits = set()
    wait_markers = defaultdict(list)
    for line in native:
        event = PARSER['EVENT'].fullmatch(line)
        if not event:
            continue
        _, phase, route, frame, a, b, _, begin, end = event.groups()
        frame, a, b, begin, end = map(int, (frame, a, b, begin, end))
        if phase == 'submission-index':
            receipt = (begin, a, b)
            if receipt not in markers[route, frame]:
                markers[route, frame].append(receipt)
        elif phase == 'queue' and end:
            submits.add((route, frame, begin, end))
        elif phase == 'wait-for-submission':
            receipt = (begin, a, b)
            if receipt not in wait_markers[route, frame]:
                wait_markers[route, frame].append(receipt)
        elif phase == 'oldest-fence' and end:
            waits.add((route, frame, begin, end))

    mapped = {}
    ambiguous = []
    for route, frame, begin, end in sorted(submits, key=lambda span: span[2]):
        lo = ns_to_qpc_ceil(begin)
        hi = ns_to_qpc_floor(end)
        if lo < records[0]['qpc'] or hi > records[-1]['qpc']:
            continue
        marks = [(index, epoch) for when, index, epoch in markers[route, frame] if begin <= when <= end]
        ties = armed[bisect_left(submitted, lo):bisect_right(submitted, hi)]
        if len(marks) != 1 or len(ties) != 1:
            ambiguous.append(dict(source=frame, route=route, receipts=len(marks), queue_starts=len(ties)))
            continue
        entry = ties[0]
        children = kernel[entry['context'], entry['sequence']]
        dma_begin = {event['submission_id']: event['qpc'] for event in children
                     if event['id'] == 175 and event['submission_id']}
        dma_end = {event['completion_id']: event['qpc'] for event in children
                   if event['id'] == 176 and event['completion_id']}
        dma = [(start, dma_end[token]) for token, start in dma_begin.items() if token in dma_end and dma_end[token] >= start]
        index, epoch = marks[0]
        mapped[epoch, index] = dict(source=frame, route=route, epoch=epoch, submission=index,
                                    qpc_submitted=entry['qpc'], context=entry['context'], sequence=entry['sequence'],
                                    dma=sorted(dma), preempted=sum(event['preempted'] for event in children))
    joined = []
    for route, frame, begin, end in sorted(waits, key=lambda span: span[2]):
        indices = [(epoch, index) for when, index, epoch in wait_markers[route, frame] if begin <= when <= end]
        if len(indices) != 1:
            continue
        entry = mapped.get(indices[0])
        lo, hi = ns_to_qpc_floor(begin), ns_to_qpc_floor(end)
        record = dict(frame=frame, route=route, wait_ms=(hi-lo)/TICKS_PER_MS, waiting_for=indices[0], queue=entry)
        if entry and entry['dma']:
            intervals = entry['dma']
            dma_active = sum(stop-start for start, stop in intervals)/TICKS_PER_MS
            overlap = sum(max(0, min(stop, hi)-max(start, lo)) for start, stop in intervals)/TICKS_PER_MS
            record.update(dma_active_ms=dma_active, dma_wait_overlap_ms=overlap,
                          fence_return_minus_last_dma_ms=(hi-max(stop for _, stop in intervals))/TICKS_PER_MS)
        joined.append(record)
    return dict(player_pid=pid, player_sha256=run['runner_sha256'], count=len(mapped), ambiguous=ambiguous, fence_waits=joined)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('capture', type=Path)
    args = parser.parse_args()
    print(json.dumps(join(args.capture), indent=2))
