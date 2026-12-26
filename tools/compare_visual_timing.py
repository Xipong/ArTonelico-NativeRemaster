#!/usr/bin/env python3
"""Compare visual rendering, Present cadence and source-ready-to-WSI latency.

Input is a native log or public-probe ZIP recorded with AT1_VISUAL_TIMING=1.
AT1_VK_QUEUE_TIMING=1 supplies separate GPU timestamp measurements, joined by
submission index. Evaluated-state fingerprints do not prove pixel uniqueness.
"""
from __future__ import annotations

import argparse
from contextlib import contextmanager
from itertools import pairwise
import json
import math
from pathlib import Path
import re
import statistics
import zipfile

FIELDS = ('output', 'source', 'epoch', 'game_ns', 'content', 'submit',
          'begin_ns', 'submitted_ns', 'returned_ns', 'success')
SAMPLE = re.compile(r'\[visual-sample\] ' + ' '.join(name + r'=([0-9]+)' for name in FIELDS))
SAMPLE_V2 = re.compile(SAMPLE.pattern + r' thread_cpu_ns=(-1|[0-9]+)')
SAMPLE_V3 = re.compile(SAMPLE_V2.pattern + r' native_record_cpu_ns=(-1|[0-9]+)')
SAMPLE_V4 = re.compile(SAMPLE_V3.pattern + r' shown_source_epoch=(-1|[0-9]+) source_ready_ns=(-1|[0-9]+)')
JOURNAL_FORMATS = {
    '[visual-timing] begin version=1': (SAMPLE, FIELDS),
    '[visual-timing] begin version=2': (SAMPLE_V2, (*FIELDS, 'thread_cpu_ns')),
    '[visual-timing] begin version=3': (SAMPLE_V3, (*FIELDS, 'thread_cpu_ns', 'native_record_cpu_ns')),
    '[visual-timing] begin version=4': (SAMPLE_V4, (*FIELDS, 'thread_cpu_ns', 'native_record_cpu_ns',
                                                    'shown_source_epoch', 'source_ready_ns')),
}
END = re.compile(r'\[visual-timing\] end records=([0-9]+) overflow=([01])')
GPU = re.compile(r'\[at1-gpu-queue\] submit=([0-9]+) elapsed_ns=([0-9]+)')
VISUAL_SUBMIT = re.compile(r'\[visual-gpu-submit\] output=([0-9]+) submit=([0-9]+) '
                           r'game_ns=(-?[0-9]+) epoch=([0-9]+) scene_reused=([01])')


@contextmanager
def native_log(path: Path):
    if path.suffix.lower() == '.zip':
        with zipfile.ZipFile(path) as archive:
            matches = [name for name in archive.namelist() if Path(name).name == 'native.log']
            if len(matches) != 1:
                raise ValueError('one native.log required')
            with archive.open(matches[0]) as stream:
                yield (line.decode('utf-8') for line in stream)
    else:
        with path.open(encoding='utf-8') as stream:
            yield stream


def load(path: Path) -> tuple[list[dict], dict[int, int]]:
    rows, gpu, visual_submits = [], {}, {}
    state, overflow = 'absent', False
    sample, fields = SAMPLE, FIELDS
    with native_log(path) as lines:
        for line in lines:
            line = line.rstrip('\r\n')
            if line in JOURNAL_FORMATS:
                if state != 'absent':
                    raise ValueError('duplicate visual timing journal')
                state = 'open'
                sample, fields = JOURNAL_FORMATS[line]
            elif line.startswith('[visual-sample]'):
                match = sample.fullmatch(line)
                if state != 'open' or not match:
                    raise ValueError('malformed or out-of-journal visual sample')
                row = dict(zip(fields, map(int, match.groups()), strict=True))
                if (not row['output'] or not row['submit'] or row['success'] not in (0, 1) or
                        not 0 < row['begin_ns'] <= row['submitted_ns'] <= row['returned_ns']):
                    raise ValueError('invalid visual timestamp order')
                if 'shown_source_epoch' in row:
                    visible = row['shown_source_epoch'] >= 0
                    ready = row['source_ready_ns']
                    if ((visible and (not row['success'] or not row['source'])) or
                            (ready != -1 and (not visible or not 0 < ready <= row['begin_ns']))):
                        raise ValueError('invalid visual source receipt')
                if rows:
                    prior = rows[-1]
                    if (row['output'] != prior['output'] + 1 or row['submit'] <= prior['submit'] or
                            row['begin_ns'] < prior['returned_ns'] or
                            (row['epoch'] == prior['epoch'] and row['game_ns'] < prior['game_ns'])):
                        raise ValueError('visual output, queue or game clock rewound')
                rows.append(row)
            elif line.startswith('[visual-timing] end'):
                match = END.fullmatch(line)
                if state != 'open' or not match or int(match[1]) != len(rows):
                    raise ValueError('incomplete visual timing journal')
                state, overflow = 'closed', bool(int(match[2]))
            elif line.startswith('[visual-gpu-submit]'):
                match = VISUAL_SUBMIT.fullmatch(line)
                if not match:
                    raise ValueError('malformed visual GPU submission receipt')
                output, submit, game_ns, epoch, reused = map(int, match.groups())
                key = (output, submit)
                receipt = game_ns, epoch, reused
                if key in visual_submits and visual_submits[key] != receipt:
                    raise ValueError('conflicting visual GPU submission receipts')
                visual_submits[key] = receipt
            elif line.startswith('[at1-gpu-queue] submit='):
                match = GPU.fullmatch(line)
                if not match:
                    raise ValueError('malformed GPU timestamp interval')
                index, duration = map(int, match.groups())
                if index <= 0:
                    raise ValueError('invalid GPU submission index')
                if index in gpu and gpu[index] != duration:
                    raise ValueError('conflicting GPU submission timestamps')
                gpu[index] = duration
    if state != 'closed' or overflow or not rows:
        raise ValueError('missing, empty or overflowed visual timing journal')
    for row in rows:
        receipt = visual_submits.get((row['output'], row['submit']))
        if receipt is not None and receipt[:2] == (row['game_ns'], row['epoch']):
            row['scene_reused'] = bool(receipt[2])
    return rows, gpu


def distribution(values: list[float]) -> dict:
    values = sorted(values)
    n = len(values)
    return {'samples': n, 'mean_ms': statistics.mean(values) if n else None,
            'p50_ms': values[math.ceil(n*.50)-1] if n else None,
            'p95_ms': values[math.ceil(n*.95)-1] if n else None,
            'p99_ms': values[math.ceil(n*.99)-1] if n else None,
            'p999_ms': values[math.ceil(n*.999)-1] if n else None,
            'max_ms': values[-1] if n else None}


def gpu_work_per_present(rows: list[dict], gpu: dict[int, int], bounds=None) -> dict:
    """Charge all serial queue submissions through each successful Present."""
    submits = iter(sorted(gpu.items()))
    sample = next(submits, None)
    previous = 0 if rows[0]['output'] == 1 else None
    costs = []
    reused = recorded = unknown = 0
    missing = 0
    peak = None
    for row in rows:
        if not row['success']:
            continue
        last = row['submit']
        total = count = 0
        first = sample[0] if sample is not None else None
        while sample is not None and sample[0] <= last:
            total += sample[1]
            count += 1
            sample = next(submits, None)
        if bounds is None or bounds[0] <= row['source'] <= bounds[1]:
            if 'scene_reused' not in row:
                unknown += 1
            elif row['scene_reused']:
                reused += 1
            else:
                recorded += 1
            if previous is None or first != previous + 1 or count != last - previous:
                missing += 1
            else:
                costs.append(total / 1e6)
                if peak is None or total > peak['gpu_ns']:
                    peak = dict(output=row['output'], source=row['source'], game_ns=row['game_ns'],
                                first_submit=previous+1, last_submit=last, gpu_ns=total)
        previous = last
    return dict(complete=distribution(costs), incomplete_intervals=missing, peak=peak,
                presents_by_scene_receipt=dict(reused=reused, not_reused=recorded, unknown=unknown),
                complete_coverage=bool(costs) and not missing)


def summarize(rows: list[dict], gpu: dict[int, int]) -> dict:
    shown = [r for r in rows if r['success']]
    intervals, previous, known, changes = [], None, 0, 0
    for row in shown:
        if not row['content']:
            previous = None  # do not manufacture a bridge across unknown pixels
            continue
        known += 1
        identity = row['epoch'], row['content']
        if previous is not None and identity == (previous['epoch'], previous['content']):
            continue
        changes += 1
        if previous is not None:
            intervals.append((row['returned_ns']-previous['returned_ns'])/1e6)
        previous = row
    gaps = [(b['returned_ns']-a['returned_ns'])/1e6 for a, b in pairwise(shown)]
    span = shown[-1]['returned_ns']-shown[0]['returned_ns'] if len(shown) > 1 else 0
    first_shown = {}
    for row in shown:
        if row.get('shown_source_epoch', -1) >= 0:
            first_shown.setdefault((row['shown_source_epoch'], row['source']), row)
    source_wall = [(row['returned_ns'] - row['source_ready_ns']) / 1e6
                   for row in first_shown.values() if row['source_ready_ns'] >= 0]
    # Receipts pin the original EE source even when interpolation changes the
    # fingerprint. Time the first successful return for each source and don't
    # turn an epoch transition into a steady-state cadence sample.
    source_gaps = [(b['returned_ns'] - a['returned_ns']) / 1e6
                   for a, b in pairwise(first_shown.values())
                   if a['shown_source_epoch'] == b['shown_source_epoch']]
    gpu_values = [gpu[r['submit']]/1e6 for r in rows if r['submit'] in gpu]
    native_values = [r['native_record_cpu_ns']/1e6 for r in rows if r.get('native_record_cpu_ns', -1) >= 0]
    total_cpu = [(r['thread_cpu_ns'] + r['native_record_cpu_ns'])/1e6 for r in rows
                 if r.get('thread_cpu_ns', -1) >= 0 and r.get('native_record_cpu_ns', -1) >= 0]
    cpu_values = [r['thread_cpu_ns']/1e6 for r in rows if r.get('thread_cpu_ns', -1) >= 0]
    return {
        'outputs': len(rows), 'successful_presents': len(shown),
        'failed_presents': len(rows)-len(shown),
        'render_cpu_wall': distribution([(r['submitted_ns']-r['begin_ns'])/1e6 for r in rows]),
        'render_thread_cpu': distribution(cpu_values) if cpu_values else None,
        'render_thread_cpu_coverage': len(cpu_values)/len(rows),
        'native_record_thread_cpu': distribution(native_values) if native_values else None,
        'total_record_cpu': distribution(total_cpu) if total_cpu else None,
        'total_record_cpu_coverage': len(total_cpu)/len(rows),
        'gpu_render': distribution(gpu_values) if gpu_values else None,
        'gpu_coverage': len(gpu_values)/len(rows),
        'distinct_shown_sources': len(first_shown) if 'shown_source_epoch' in rows[0] else None,
        'distinct_source_present_gaps': distribution(source_gaps) if 'shown_source_epoch' in rows[0] else None,
        'source_ready_to_first_present_return': distribution(source_wall) if source_wall else None,
        'source_ready_to_first_present_coverage': len(source_wall)/len(first_shown) if first_shown else None,
        'present_gaps': distribution(gaps),
        'present_hz': (len(shown)-1)*1e9/span if span else None,
        'submit_to_present_return': distribution([(r['returned_ns']-r['submitted_ns'])/1e6 for r in shown]),
        'known_visual_states': known, 'changed_visual_states': changes,
        'unchanged_visual_states': known-changes, 'unknown_visual_states': len(shown)-known,
        'changed_visual_state_gaps': distribution(intervals),
        'physical_display_latency': None,
        'scope': 'EE source-ready through application Present where receipts match, render CPU and GPU timestamps; physical display timing unavailable',
    }


def summarize_transition(rows: list[dict], gpu: dict[int, int], source: int) -> dict:
    shown = [r for r in rows if r['success'] and r.get('shown_source_epoch', -1) >= 0]
    crossings = [(a, b) for a, b in pairwise(shown)
                 if a['shown_source_epoch'] == b['shown_source_epoch'] and a['source'] < source <= b['source']]
    if len(crossings) != 1:
        raise ValueError(f'expected one visible crossing of source {source} in a single epoch')
    previous, first = crossings[0]
    ready = first['source_ready_ns']
    return {
        'authored_boundary_source': source,
        'last_before_source': previous['source'],
        'first_after_source': first['source'],
        'first_after_game_ns': first['game_ns'],
        'first_after_submission': first['submit'],
        'present_gap_ms': (first['returned_ns'] - previous['returned_ns']) / 1e6,
        'source_ready_to_present_return_ms': (first['returned_ns'] - ready) / 1e6 if ready >= 0 else None,
        'submit_to_present_return_ms': (first['returned_ns'] - first['submitted_ns']) / 1e6,
        'first_after_gpu_ms': gpu[first['submit']] / 1e6 if first['submit'] in gpu else None,
        'intervening_gpu_submissions': [
            {'submission': submit, 'elapsed_ms': duration / 1e6}
            for submit, duration in sorted(gpu.items()) if previous['submit'] < submit < first['submit']
        ],
    }


def queue_window(rows: list[dict], gpu: dict[int, int], first: int, last: int) -> dict | None:
    """Include queued source work between the preceding receipt and the last selected output."""
    shown = [row for row in rows if row['success'] and row.get('shown_source_epoch', -1) >= 0]
    selected = [i for i, row in enumerate(shown) if first <= row['source'] <= last]
    if not selected:
        return None
    begin, end = selected[0], selected[-1]
    epoch = shown[begin]['shown_source_epoch']
    if (len(selected) != end - begin + 1 or
            any(row['shown_source_epoch'] != epoch for row in shown[begin:end+1])):
        raise ValueError('source window crosses multiple visibility epochs')
    previous = shown[begin-1] if begin and shown[begin-1]['shown_source_epoch'] == epoch else None
    low = previous['submit'] + 1 if previous else shown[begin]['submit']
    high = shown[end]['submit']
    samples = [(submit, duration) for submit, duration in gpu.items() if low <= submit <= high]
    visible = {row['submit'] for row in shown[begin:end+1]}
    largest = []
    for submit, duration in sorted(samples, key=lambda pair: (-pair[1], pair[0]))[:5]:
        following = next(row for row in shown[begin:end+1] if row['submit'] >= submit)
        largest.append(dict(submission=submit, elapsed_ms=duration/1e6,
                            next_shown_source=following['source'], next_shown_submit=following['submit'],
                            next_shown_game_ns=following['game_ns'], presented=submit in visible))
    return dict(first_submission=low, last_submission=high,
                timed_submissions=len(samples), index_span=high-low+1,
                all_queue=distribution([duration/1e6 for _, duration in samples]),
                other_queue=distribution([duration/1e6 for submit, duration in samples if submit not in visible]),
                heaviest=largest)


def boot_timing(path: Path, rows: list[dict], bounds: tuple[int, int] | None) -> dict:
    """Compare host-clock receipts, not an additive estimate or display latency."""
    stages = {}
    with native_log(path) as lines:
        for line in lines:
            if not line.startswith('[boot-profile]'):
                continue
            mark = re.fullmatch(r'\[boot-profile\] stage=([a-z-]+) ns=([0-9]+)', line.rstrip('\r\n'))
            if not mark or mark[1] in stages:
                raise ValueError('invalid or duplicate boot profile marker')
            stages[mark[1]] = int(mark[2])
    if not {'host-enter', 'mount-ready', 'graphics-ready', 'ee-boot'} <= stages.keys():
        raise ValueError('incomplete boot profile; record AT1_BOOT_PROFILE=1 from host entry')
    start = stages['host-enter']
    first = next((r for r in rows if r['success']), None)
    if not first or rows[0]['output'] != 1:
        raise ValueError('boot profile requires a complete journal with a successful Present')
    if not (0 < start == min(stages.values()) and
            stages['mount-ready'] <= stages['graphics-ready'] <= stages['ee-boot'] ==
            max(stages.values()) <= first['returned_ns']):
        raise ValueError('inconsistent boot profile clock')
    visible = next((r for r in rows if r['success'] and r.get('shown_source_epoch', -1) >= 0
                    and (not bounds or bounds[0] <= r['source'] <= bounds[1])), None)
    return {
        'host_to_stage_ms': {stage: (ns-start)/1e6 for stage, ns in stages.items()},
        'host_to_first_present_return_ms': (first['returned_ns']-start)/1e6,
        'first_shown_in_range': {'source': visible['source'], 'epoch': visible['shown_source_epoch'],
                                 'host_to_return_ms': (visible['returned_ns']-start)/1e6} if visible else None,
    }


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--before', type=Path, required=True)
    parser.add_argument('--after', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--range', dest='source_range', metavar='FIRST:LAST',
                        help='select outputs whose latest EE source token is in the inclusive range')
    parser.add_argument('--transition-source', type=int, metavar='SOURCE',
                        help='measure the successful Presents that straddle this authored source boundary')
    parser.add_argument('--boot', action='store_true',
                        help='require host startup marks and report first Present and first shown source in range')
    parser.add_argument('--require-complete-gpu-work', action='store_true',
                        help='fail if any selected GPU interval lacks timing coverage')
    args = parser.parse_args()
    if args.transition_source is not None and args.transition_source < 1:
        parser.error('--transition-source must be positive')
    bounds = None
    if args.source_range:
        if not re.fullmatch(r'[0-9]+:[0-9]+', args.source_range):
            parser.error('--range must be FIRST:LAST')
        bounds = tuple(map(int, args.source_range.split(':')))
        if not 1 <= bounds[0] <= bounds[1]:
            parser.error('--range must be ordered positive source tokens')
    report = {}
    incomplete_gpu_work = []
    for name in ('before', 'after'):
        path = getattr(args, name)
        rows, gpu = load(path)
        startup = boot_timing(path, rows, bounds) if args.boot else None
        queue = queue_window(rows, gpu, *bounds) if bounds else None
        present_work = gpu_work_per_present(rows, gpu, bounds)
        if not present_work['complete_coverage']:
            incomplete_gpu_work.append(name)
        if bounds:
            rows = [r for r in rows if bounds[0] <= r['source'] <= bounds[1]]
        if not rows:
            raise ValueError('no visual outputs in requested range: ' + name)
        report[name] = summarize(rows, gpu)
        if startup is not None:
            report[name]['boot'] = startup
        report[name]['gpu_work_per_successful_present'] = present_work
        if queue is not None:
            report[name]['queue_window'] = queue
        if args.transition_source is not None:
            report[name]['transition'] = summarize_transition(rows, gpu, args.transition_source)
    args.output.parent.mkdir(parents=True, exist_ok=True)
    text = json.dumps(report, ensure_ascii=False, indent=2)+'\n'
    args.output.write_text(text, encoding='utf-8')
    print(text, end='')
    if args.require_complete_gpu_work and incomplete_gpu_work:
        parser.exit(2, 'Incomplete GPU work coverage: ' + ', '.join(incomplete_gpu_work) + '\n')
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
