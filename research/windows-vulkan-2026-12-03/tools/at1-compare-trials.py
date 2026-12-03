"""Join PLAYER source tokens to their Win32 Present_Start and display events."""

import argparse
from bisect import bisect_left, bisect_right
from collections import Counter, defaultdict
from csv import DictReader
from decimal import Decimal
import json
from math import ceil
from pathlib import Path
import re
from statistics import median
from zipfile import ZipFile


TAIL = re.compile(r'^\[at1-tail\] kind=(\S+) frame=(\d+) a=(\d+) b=(\d+) begin=(\d+) end=(\d+)$')
CLOCK = re.compile(r'^\[source-clock\] frame=(\d+) phase=attempt stamp_ns=(\d+) cap_ns=(\d+) now_ns=(\d+)$')
ACK = re.compile(r'^\[native-source-ack\] frame=(\d+) nanoseconds=(\d+)$')


def milliseconds(ns):
    return float(ns / 1_000_000)


def distribution(values):
    values = sorted(values)
    if not values:
        return {'n': 0}
    return {
        'n': len(values), 'p50': round(median(values), 4),
        'p95': round(values[ceil(.95 * len(values)) - 1], 4),
        'p99': round(values[ceil(.99 * len(values)) - 1], 4),
        'max': round(values[-1], 4),
    }


def read_native(root):
    with ZipFile(root / 'game/public-probe.zip') as archive:
        return json.loads(archive.read('public-probe.json')), archive.read('native.log').decode().splitlines()


def read_display(root, launch, allow_partial_tail):
    if launch['desktop'] != r'WinSta0\Default' or launch['qpc_frequency_hz'] != 10_000_000:
        raise ValueError('Expected visible PLAYER with verified 10 MHz QPC')
    with (root / 'display.csv').open(newline='', encoding='utf-8-sig') as file:
        rows = list(DictReader(file))
    incomplete = [index for index, row in enumerate(rows) if not row['ProcessID'] or not row['QPCTime']]
    if incomplete and not (allow_partial_tail and incomplete == [len(rows) - 1]):
        raise ValueError('PresentMon CSV contains an incomplete row')
    if incomplete:
        rows.pop()
    rows = [row for row in rows if int(row['ProcessID']) == launch['pid']]
    if len({row['SwapChainAddress'] for row in rows}) != 1:
        raise ValueError('Expected one PLAYER swapchain')
    with (root / 'etw-session.csv').open(newline='') as file:
        loss = [row for row in DictReader(file) if row['status'] == '0']
    if not loss or any(int(sample[field]) for sample in loss for field in
                       ('events_lost', 'logging_buffers_lost', 'realtime_buffers_lost')):
        raise ValueError('ETW session loss could not be ruled out')
    by_qpc = {int(row['QPCTime']): row for row in rows}
    if len(rows) != len(by_qpc):
        raise ValueError('Duplicate PresentMon QPC timestamps')
    return by_qpc, [int(sample['qpc']) for sample in loss], len(incomplete)


def read_ee_timing(root, source_bounds):
    source = root / 'game/out/frame-timing.txt'
    if not source.is_file():
        return {}
    with source.open() as file:
        header = next(file).split()
        rows = [dict(zip(header, row.split(), strict=True)) for row in file if row.strip()]
    first, last = source_bounds
    rows = [row for row in rows if first <= int(row['frame']) <= last]
    return {key: distribution([float(row[key]) for row in rows])
            for key in ('wall_ms', 'cpu_ms', 'wait_window_ms', 'wait_sound_ms')}


def analyze(root, source_bounds, allow_partial_tail=False):
    run, native = read_native(root)
    if run['exit_code'] or '[at1-tail] event limit reached' in native:
        raise ValueError('Replay failed or native tail was truncated')
    phase = defaultdict(lambda: defaultdict(list))
    acks = defaultdict(list)
    clocks = {}
    for line in native:
        match = TAIL.fullmatch(line)
        if match:
            kind, frame, a, b, start, end = match.groups()
            phase[int(frame)][kind].append(tuple(map(int, (start, end, a, b))))
        match = ACK.fullmatch(line)
        if match:
            acks[int(match[1])].append(int(match[2]))
        match = CLOCK.fullmatch(line)
        if match:
            frame, stamp, cap, now = map(int, match.groups())
            clocks[frame] = (stamp, cap, now)

    first, last = source_bounds
    counts = Counter()
    stats = defaultdict(list)
    covered = []
    prior = None
    display_available = (root / 'display.csv').is_file()
    if display_available:
        display, loss, tail_rows_removed = read_display(root, run['private_launch'], allow_partial_tail)
        ticks = sorted(display)
    else:
        display, ticks, loss = {}, [], []
        tail_rows_removed = 0
    present_frames = []
    display_modes = Counter()
    display_times = []
    rows = []
    for frame in range(first - 1, last + 1):
        scored = frame >= first
        stamp = clocks.get(frame)
        receipt = {'frame': frame}
        if stamp:
            phase_offset = milliseconds(stamp[1] - stamp[0])
            if scored:
                stats['stamp_to_deadline_ms'].append(phase_offset)
                receipt.update(phase_ms=phase_offset, admission_late_ms=milliseconds(stamp[2]-stamp[1]))

        timestamps = acks[frame]
        if scored:
            counts['application_acked'] += bool(timestamps)
            counts['duplicate_acks'] += max(0, len(timestamps) - 1)
            if timestamps and acks[frame - 1]:
                stats['application_ack_gap_ms'].append(milliseconds(timestamps[0] - acks[frame - 1][0]))

        for start, end, _, _ in phase[frame]['present']:
            begin = bisect_left(ticks, (start + 99) // 100)
            finish = bisect_right(ticks, end // 100)
            if not display_available or begin == finish:
                continue
            if finish != begin + 1 or ticks[begin] in covered:
                raise ValueError(f'Ambiguous Present_Start on source {frame}')
            qpc = ticks[begin]
            covered.append(qpc)
            row = display[qpc]
            if row['Dropped'] != '0' or not row['msUntilDisplayed'] or Decimal(row['msUntilDisplayed']) <= 0:
                counts['dropped_source_presents'] += scored
                continue
            present_frames.append(frame)
            delay = Decimal(row['msUntilDisplayed'])
            shown = Decimal(qpc * 100) + delay * 1_000_000
            display_times.append(shown)
            if scored:
                display_modes[row['PresentMode']] += 1
                stats['present_to_display_ms'].append(float(delay))
                if row['msUntilRenderComplete']:
                    ready = Decimal(row['msUntilRenderComplete'])
                    stats['present_to_render_complete_ms'].append(float(ready))
                    stats['render_complete_to_display_ms'].append(float(delay - ready))
                if row.get('msGPUActive'):
                    active = Decimal(row['msGPUActive'])
                    if active >= 0:
                        receipt['presentmon_gpu_active_ms'] = float(active)
                        stats['presentmon_gpu_active_ms'].append(float(active))
                publish = phase[frame]['ee-present-enqueue']
                previous_edge = phase[frame - 1]['ee-source-edge']
                if len(publish) == 1:
                    publish_delay = milliseconds(shown - publish[0][0])
                    stats['publish_to_display_ms'].append(publish_delay)
                    receipt['publish_to_display_ms'] = publish_delay
                if len(previous_edge) == 1:
                    stats['previous_ee_edge_to_display_ms'].append(milliseconds(shown - previous_edge[0][1]))
                if prior is not None:
                    shown_gap = milliseconds(shown - prior[0])
                    stats['displayed_source_gap_ms'].append(shown_gap)
                    receipt['displayed_source_gap_ms'] = shown_gap
                    stats['present_start_gap_ms'].append((qpc - prior[1]) / 10_000)
            prior = (shown, qpc)
        if scored:
            rows.append(receipt)
        if scored and len(phase[frame]['acquire']) == 1:
            start, end, _, _ = phase[frame]['acquire'][0]
            stats['surface_acquire_ms'].append(milliseconds(end - start))

    rates = {}
    if display_available and not covered:
        raise ValueError('No unambiguous PLAYER Present_Start joined to source')
    if covered:
        low, high = min(covered), max(covered)
        if not any(tick > high for tick in loss):
            raise ValueError('No verified ETW loss sample after the measured window')
        if tail_rows_removed and (ticks[-1] <= high or any(end >= ticks[-1] * 100
                for frame in range(first, last + 1) for _, end, _, _ in phase[frame]['present'])):
            raise ValueError('Truncated capture does not extend beyond the measured window')
        extra = set(ticks[bisect_left(ticks, low):bisect_right(ticks, high)]) - set(covered)
        counts['unmatched_present_starts'] = len(extra)
        originals = [frame for frame in present_frames if frame >= first]
        counts['displayed_unique_originals'] = len(set(originals))
        counts['extra_displayed_source_matches'] = len(originals) - len(set(originals))
        counts['displayed_originals_missing'] = last - first + 1 - len(set(originals))
        if len(display_times) > 1:
            rates['displayed_unique_per_second'] = round(
                1000 * (len(set(present_frames))-1) / milliseconds(display_times[-1] - display_times[0]), 3)
    counts['displayed_source_gaps_over_20_ms'] = sum(gap > 20 for gap in stats['displayed_source_gap_ms'])
    return {
        'player_sha256': run['runner_sha256'], 'source_window': [first, last],
        'route': run['route'], 'gpu_adapter': run['adapter'],
        'process_cpu_seconds': run['private_launch'].get('cpu_seconds'),
        'ee_timing_ms': read_ee_timing(root, source_bounds),
        'counts': counts, 'rates': rates, 'display_modes': display_modes,
        'partial_display_tail_rows_removed': tail_rows_removed,
        'distributions_ms': {key: distribution(values) for key, values in stats.items()},
        'phase_rows': rows,
    }


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('capture_dirs', type=Path, nargs='+')
    parser.add_argument('--window', nargs=2, type=int, default=(1420, 1533))
    parser.add_argument('--allow-partial-tail', action='store_true')
    parser.add_argument('--output', type=Path, required=True)
    arguments = parser.parse_args()
    results = {str(root): analyze(root, arguments.window, arguments.allow_partial_tail) for root in arguments.capture_dirs}
    arguments.output.write_text(json.dumps(results, indent=2) + '\n', encoding='utf-8')
    print(json.dumps({run: {key: value for key, value in data.items() if key != 'phase_rows'}
                      for run, data in results.items()}, indent=2))
