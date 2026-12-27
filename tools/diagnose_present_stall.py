#!/usr/bin/env python3
"""Join PLAYER Present receipts to Vulkan timestamps by submission, not frame."""
import argparse
import json
import re
import sys
import time
from pathlib import Path

from compare_visual_timing import load, native_log
from gpu_pass_timing import read_passes, select_submissions

NATIVE = re.compile(r'^(\d+) \[at1-vulkan-trace\] (begin|end) vkQueuePresentKHR\b(.*)$')
SUBMISSION = re.compile(r'\bsubmission=(\d+)\b')


def stamp_vulkan(lines, out, clock=time.monotonic_ns):
    """Stamp receipt at the log reader; these are not in-driver timestamps."""
    for line in lines:
        if line.startswith(b'[at1-vulkan-trace]'):
            line = str(clock()).encode('ascii') + b' ' + line
        out.write(line)


def unique_add(rows, key, value):
    # A device reset can reuse native submission numbers. The backend GPU
    # report does not carry the host epoch, so ambiguous joins stay unknown.
    rows[key] = value if key not in rows else None


def native_present_spans(lines):
    native = {}
    pending = None
    depth = 0
    for line in map(str.rstrip, lines):
        match = NATIVE.fullmatch(line)
        if not match:
            continue
        timestamp, event, details = match.groups()
        timestamp = int(timestamp)
        if event == 'begin':
            depth += 1
            index = SUBMISSION.search(details)
            # End traces have no submission ID. Interleaving is ambiguous.
            pending = (int(index[1]), timestamp) if depth == 1 and index else None
        elif depth:
            depth -= 1
            if depth == 0 and pending:
                index, started = pending
                if timestamp >= started:
                    unique_add(native, index, timestamp - started)
                pending = None
    return native


def summarize_stalls(rows, gpu, native, first=0, last=None, limit=8, rank_by='present'):
    # The shared receipt loader verifies a complete journal and increasing,
    # non-repeated submission indices before any join.
    visuals = [v for v in rows if v['success'] and v.get('shown_source_epoch', -1) >= 0]
    reports = []
    previous = None
    for v in visuals:
        output = v['returned_ns']
        # A long wall interval is different from the cost of the same frame's
        # submission, and is only defined between successive successful returns.
        gap = output - previous if previous is not None else None
        previous = output
        if v['source'] < first or (last is not None and v['source'] > last):
            continue
        index = v['submit']
        reports.append({
            'source': v['source'], 'output': v['output'], 'epoch': v['epoch'],
            'submit': index,
            'since_previous_present_return_ns': gap,
            'host_begin_to_submit_ns': v['submitted_ns'] - v['begin_ns'],
            'host_submit_to_present_return_ns': output - v['submitted_ns'],
            'gpu_timestamp_span_ns': gpu.get(index),
            'present_trace_reader_span_ns': native.get(index),
        })
    metric = {'present': 'host_submit_to_present_return_ns',
              'gap': 'since_previous_present_return_ns', 'gpu': 'gpu_timestamp_span_ns'}[rank_by]
    reports.sort(key=lambda r: -1 if r[metric] is None else r[metric], reverse=True)
    return reports[:limit]


WSI_BOUNDARY = re.compile(r'^\[at1-wsi-timing\] (begin|end) surface=(\d+) samples=(\d+) dropped=(\d+)$')
WSI_ROW = re.compile(
    r'^\[at1-wsi-timing\] surface=(\d+) attempt=(\d+) generation=(\d+) slot=(\d+) '
    r'target=(\d+) timeout_ns=(\d+) status=(\d+) timeline_ns=(\d+|-) fence_ns=(\d+|-) '
    r'acquire_ns=(\d+|-) present_submit=(\d+|-) present_ns=(\d+|-) present_vk=(-?\d+|-)$')
WSI_KEYS = ('surface', 'attempt', 'generation', 'slot', 'target', 'timeout_ns', 'status',
            'timeline_ns', 'fence_ns', 'acquire_ns', 'present_submit', 'present_ns', 'present_vk')


def wsi_summary(lines, limit=8):
    """Report only complete per-surface host journals; no cross-device GPU join."""
    active, completed = {}, {}
    for line in map(str.rstrip, lines):
        if not line.startswith('[at1-wsi-timing]'):
            continue
        if boundary := WSI_BOUNDARY.fullmatch(line):
            kind, surface, count, dropped = boundary.groups()
            surface, count, dropped = map(int, (surface, count, dropped))
            if dropped or count > 65536:
                raise ValueError('overflowed WSI journal; shorten the capture')
            if kind == 'begin':
                if surface in active or surface in completed:
                    raise ValueError('duplicate WSI journal')
                active[surface] = (count, [])
            elif surface not in active:
                raise ValueError('WSI footer without header')
            else:
                expected, rows = active.pop(surface)
                if expected != count or len(rows) != count:
                    raise ValueError('WSI journal count mismatch')
                completed[surface] = rows
            continue
        row_match = WSI_ROW.fullmatch(line)
        if not row_match:
            raise ValueError('malformed WSI journal row')
        row = dict(zip(WSI_KEYS, (None if x == '-' else int(x) for x in row_match.groups())))
        if row['surface'] not in active:
            raise ValueError('WSI row without header')
        count, rows = active[row['surface']]
        paired = [row[k] is not None for k in ('present_submit', 'present_ns', 'present_vk')]
        success = row['status'] in (1, 2)
        if (row['attempt'] != len(rows) + 1 or len(rows) >= count
                or row['status'] not in (1, 2, 3, 4, 5, 6)
                or row['timeline_ns'] is None or (success and row['acquire_ns'] is None)
                or (any(paired) and (not all(paired) or not success or row['present_submit'] < 1))):
            raise ValueError('inconsistent WSI journal row')
        rows.append(row)
    if active or not completed:
        raise ValueError('missing or incomplete WSI journal (AT1_VK_WSI_TIMING=1, exit normally)')

    reports = []
    for surface, rows in sorted(completed.items()):
        spans = {}
        for field in ('timeline_ns', 'fence_ns', 'acquire_ns', 'present_ns'):
            values = sorted(r[field] for r in rows if r[field] is not None)
            worst = sorted((r for r in rows if r[field] is not None),
                           key=lambda r: r[field], reverse=True)[:limit]
            spans[field] = {
                'samples': len(values),
                'p50_ns': values[(len(values) - 1) * 50 // 100] if values else None,
                'p95_ns': values[(len(values) - 1) * 95 // 100] if values else None,
                'p99_ns': values[(len(values) - 1) * 99 // 100] if values else None,
                'max_ns': values[-1] if values else None,
                'over_240hz_budget': sum(v > 1e9 / 240 for v in values),
                'over_120hz_budget': sum(v > 1e9 / 120 for v in values),
                'worst': worst,
            }
        reports.append({'surface': surface, 'attempts': len(rows),
                        'acquisition_status_counts': {status: sum(r['status'] == status for r in rows)
                                                      for status in sorted({r['status'] for r in rows})},
                        'present_calls': sum(r['present_ns'] is not None for r in rows),
                        'spans': spans})
    return reports


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('log', type=Path, nargs='?')
    parser.add_argument('--stamp-vulkan', action='store_true',
                        help='copy stdin to stdout with reader timestamps on Vulkan trace lines')
    parser.add_argument('--from-source', type=int, default=0)
    parser.add_argument('--to-source', type=int)
    parser.add_argument('--limit', type=int, default=8)
    parser.add_argument('--rank-by', choices=('present', 'gap', 'gpu'), default='present')
    detail = parser.add_mutually_exclusive_group()
    detail.add_argument('--gpu-passes', action='store_true', help='join pass timing to Present and preceding submissions')
    detail.add_argument('--wsi-only', action='store_true', help='summarize native WSI host spans without GPU timing')
    detail.add_argument('--gpu-passes-only', action='store_true', help='rank GPU scopes without requiring Present receipts')
    parser.add_argument('--submission', type=int, action='append', default=[], help='explicit GPU submission index (repeatable)')
    parser.add_argument('--lookback-submissions', type=int, default=16, help='preceding submissions, never attributed to the Present frame')
    args = parser.parse_args()
    if args.stamp_vulkan:
        if args.log is not None:
            parser.error('--stamp-vulkan reads stdin, not a file')
        stamp_vulkan(sys.stdin.buffer, sys.stdout.buffer)
        return
    if args.log is None or args.limit < 1 or args.from_source < 0 or (
        args.to_source is not None and args.to_source < args.from_source
    ):
        parser.error('provide a log, valid source range and positive limit')
    if args.lookback_submissions < 0 or any(i < 1 for i in args.submission):
        parser.error('invalid GPU submission selection')
    if args.submission and not (args.gpu_passes or args.gpu_passes_only):
        parser.error('--submission requires --gpu-passes or --gpu-passes-only')
    try:
        if args.wsi_only:
            with native_log(args.log) as lines:
                print(json.dumps(wsi_summary(lines, args.limit), indent=2))
            return
        passes = None
        if args.gpu_passes or args.gpu_passes_only:
            with native_log(args.log) as lines:
                passes = read_passes(lines)
        if args.gpu_passes_only:
            rows = select_submissions(passes, explicit=args.submission, limit=args.limit)
        else:
            rows, gpu = load(args.log)
            with native_log(args.log) as lines:
                native = native_present_spans(lines)
            rows = summarize_stalls(rows, gpu, native, args.from_source, args.to_source, args.limit, args.rank_by)
            if not rows:
                parser.error('no successful sourced Present receipts in the requested range')
            if passes is not None:
                rows = {'present_stalls': rows, **select_submissions(passes, explicit=args.submission,
                    presents=[row['submit'] for row in rows], lookback=args.lookback_submissions, limit=args.limit)}
    except (OSError, ValueError) as error:
        parser.exit(1, f'{error}\n')
    print(json.dumps(rows, indent=2))


if __name__ == '__main__':
    main()
