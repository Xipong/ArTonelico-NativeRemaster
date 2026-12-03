#!/usr/bin/env python3
"""Measure field click response from SDL dequeue to PresentMon Displayed."""
from __future__ import annotations

import argparse
from bisect import bisect_left, bisect_right
import csv
from decimal import Decimal
import json
import math
from pathlib import Path
import re
import struct
from typing import NamedTuple

from compare_source_scanout import address, native_records as scanout_records, ordered_display, present_rows


HEADER = re.compile(r'\[input-qa\] pid=(\d+) qpc_hz=(\d+) count=(\d+) overflow=([01])')
RECORD = re.compile(r'\[input-qa-(sdl|dispatch|goal|sweep|world)\]' + r' (\d+)' * 8)
SPAN = re.compile(r'\[at1-tail\] kind=present frame=(\d+) a=\d+ b=\d+ begin=(\d+) end=(\d+)')
ACK = re.compile(r'\[native-source-ack\] frame=(\d+) nanoseconds=(\d+)')
ATTEMPT = re.compile(r'\[source-clock\] frame=(\d+) phase=attempt stamp_ns=\d+ cap_ns=\d+ now_ns=\d+')
ETW_COUNTS = ('events_lost', 'logging_buffers_lost', 'realtime_buffers_lost')


class Display(NamedTuple):
    shown: Decimal
    source: int
    present_qpc: int


def require(condition, detail):
    if not condition:
        raise ValueError(detail)


def native_records(lines):
    header = None
    entries = {name: [] for name in ('sdl', 'dispatch', 'goal', 'sweep', 'world')}
    for line in lines:
        if not line.startswith('[input-qa'):
            continue
        if match := HEADER.fullmatch(line.strip()):
            require(header is None, 'duplicate journal header')
            header = tuple(map(int, match.groups()))
        elif match := RECORD.fullmatch(line.strip()):
            tag, *fields = match.groups()
            entries[tag].append(tuple(map(int, fields)))
        else:
            raise ValueError('malformed input response journal record')
    require(header is not None, 'missing bounded input response journal')
    pid, hz, count, overflow = header
    require(pid > 0 and hz > 0 and not overflow and count == sum(map(len, entries.values())),
            'incomplete input response journal')
    return pid, hz, entries


def tail_bindings(log, presents, pid, chain, hz, first, last, loss_samples):
    """Promote clocked original scopes only when one OS Present_Start fits each."""
    require(hz == 10_000_000 and 0 < first < last, 'unsupported Windows QPC clock or source range')
    require(not any(line.startswith(('[at1-tail] event limit reached', '[native-source-ack-overflow]'))
                    for line in log), 'truncated original source trace')
    attempts, acks, scopes = set(), {}, {}
    for line in log:
        if match := ATTEMPT.fullmatch(line):
            frame = int(match[1])
            require(frame not in attempts, 'duplicate clocked original admission')
            attempts.add(frame)
        elif match := ACK.fullmatch(line):
            frame, stamp = map(int, match.groups())
            require(frame not in acks, 'duplicate original ACK')
            acks[frame] = stamp
        elif match := SPAN.fullmatch(line):
            frame, begin, end = map(int, match.groups())
            require(frame not in scopes and 0 < begin <= end and not (begin % 100 or end % 100),
                    'ambiguous Present scope or unexpected steady-clock to QPC conversion')
            scopes[frame] = (begin // 100, end // 100)
    require(first in scopes and last in scopes and scopes.keys() <= acks.keys() and scopes.keys() == attempts,
            'scope is missing original admission, successful ACK or source boundary')
    require(all(end * 100 <= acks[frame] for frame, (_, end) in scopes.items()), 'Present scope extends past ACK')
    lo, hi = scopes[first][0], scopes[last][1] + 1
    samples = list(csv.DictReader(loss_samples))
    coverage = [i for i, row in enumerate(samples) if int(row['status']) == 0]
    require(coverage and int(samples[coverage[0]]['qpc']) < lo and int(samples[coverage[-1]]['qpc']) >= hi and
            all(not int(row[field]) for row in samples[coverage[0]:coverage[-1]+1]
                for field in ('status', *ETW_COUNTS)),
            'missing zero-loss ETW coverage before and after the slice')
    rows, _, has_qpc, has_display, loss, _ = present_rows(presents, pid, chain, None)
    keys = sorted(rows)
    require(has_qpc and has_display and not loss and keys and keys[0] < lo and keys[-1] >= hi,
            'PresentMon lacks lossless QPC/display lead-in and drain')
    bound = {}
    for frame, (begin, end) in scopes.items():
        start, stop = bisect_left(keys, begin), bisect_right(keys, end)
        require(stop == start + 1 and keys[start] not in bound,
                f'source {frame} did not enclose one unique OS Present_Start')
        bound[keys[start]] = frame
    inside = {q: frame for q, frame in bound.items() if lo <= q < hi}
    require(keys[bisect_left(keys, lo):bisect_left(keys, hi)] == sorted(inside),
            'clocked originals do not cover every target Present in the slice')
    shown = {q: Decimal(q) + ms * hz / 1000 for q, ms in rows.items() if isinstance(ms, Decimal)}
    shown_inside = [shown[q] for q in inside if q in shown]
    require(shown_inside, 'no displayed original in the selected slice')
    first_display = min(shown_inside)
    lead = [q for q, shown_qpc in shown.items() if q < lo and shown_qpc < first_display]
    initial = max(lead, key=shown.get) if lead else None
    require(initial in bound, 'last displayed source before the slice has no exact binding')
    return [f'[native-source-capture] pid={pid} swapchain={chain:#x} qpc_hz={hz} begin_qpc={lo} end_qpc={hi}'
            f' initial_source={bound[initial]} etw_lost=0',
            *(f'[native-source-present] present_qpc={stamp} frame={frame}' for stamp, frame in sorted(inside.items()))]


def visible_events(lines, pid, chain, hz, bindings):
    capture, source, drops, _, _, _, brackets = scanout_records(bindings)
    require(capture is not None and capture[:3] == (pid, chain, hz) and not capture.lost and not brackets,
            'missing lossless exact-original bindings for the measured process and swap chain')
    lo, hi = capture.begin, capture.end
    rows, _, has_qpc, has_display, loss, outside = present_rows(lines, pid, chain, (lo, hi))
    require(rows and has_qpc and has_display and not loss and rows.keys() == source.keys() and
            all(source.values()) and drops.keys() <= rows.keys(), 'incomplete exact-original Present coverage')
    for stamp, result in rows.items():
        confirmed = stamp not in drops if isinstance(result, Decimal) else result == 'dropped' or stamp in drops
        require(confirmed, 'unresolved or contradictory display outcomes')
    shown = {stamp: Decimal(stamp) + result * hz / 1000 for stamp, result in rows.items()
             if isinstance(result, Decimal)}
    require(shown, 'slice has no observed displays')
    visible = [Display(shown[stamp], source[stamp], stamp) for stamp in ordered_display(shown)]
    require(capture.initial <= visible[0].source and all(a.source <= b.source for a, b in zip(visible, visible[1:])),
            'nonmonotonic displayed originals')
    require(not any((stamp < lo and Decimal(stamp) + ms * hz / 1000 >= visible[0].shown) or
                    (stamp >= hi and Decimal(stamp) + ms * hz / 1000 <= visible[-1].shown)
                    for stamp, ms in outside.items()), 'out-of-slice display crosses selected slice')
    return visible, (lo, hi)


def point(x, z):
    p = struct.unpack('<ff', struct.pack('<II', x, z))
    require(all(math.isfinite(v) for v in p), 'nonfinite field pose')
    return p


def vector(a, b):
    return (b[0] - a[0], b[1] - a[1])


def aligned(a, b):
    length = math.hypot(*a) * math.hypot(*b)
    return length > 0 and sum(x*y for x, y in zip(a, b)) >= 0.9*length


def one(rows):
    if len(rows) != 1:
        return None
    return next(iter(rows))


def trials(entries, visible, hz, origin, visibility, timeout_ms):
    inputs = sorted(v for v in entries['sdl'] if visible[0].shown < v[0] < visible[-1].shown)
    require(len({i[0] for i in inputs}) == len(inputs), 'duplicate SDL event QPC')
    require(inputs and len({i[6] for i in inputs}) == 1 and inputs[0][6],
            'expected actual SDL LMB dequeues from one owned window in the displayed slice')
    poses = {}
    for frame, part, lifetime, x, z, target, _, _ in entries['world']:
        if frame and part and lifetime and target:
            poses.setdefault(frame, set()).add((lifetime, point(x, z)))

    def pose(present):
        return one(poses.get(present.source, ()))

    for index, event in enumerate(inputs):
        qpc, host_frame, sdl_ticks, x, y, focused, window, device = event
        sample = dict(event_qpc=qpc, host_frame=host_frame, sdl_ticks_ms=sdl_ticks, client_xy=[x, y],
                      sdl_window=window, sdl_mouse=device)
        end = qpc + timeout_ms * hz // 1000
        if index + 1 < len(inputs):
            end = min(end, inputs[index+1][0])
        if not focused:
            yield dict(sample, outcome='unfocused')
            continue
        if origin == 'physical-mouse' and device == 0xffffffff:  # SDL_TOUCH_MOUSEID
            yield dict(sample, outcome='touch_emulated_mouse')
            continue
        sent = one([v for v in entries['dispatch'] if v[0] == qpc and v[6] == 1])
        if sent is None:
            yield dict(sample, outcome='no_unique_accepted_dispatch')
            continue
        key = sent[1:6]
        sample["target_source"] = key[1]
        require(not sent[7], 'interpolated click target requires a separate protocol')
        before_input = [p for p in visible if p.shown < qpc]
        sample['target_source_matched_display'] = before_input[-1].source == key[1]
        consumed = one([v for v in entries['goal'] if v[:5] == key])
        if consumed is None or consumed[7] != 1:
            yield dict(sample, outcome='no_unique_accepted_field_goal')
            continue
        frame, accepted_qpc = consumed[5:7]
        change = one([v for v in entries['sweep'] if v[0] == frame and accepted_qpc <= v[1] < end])
        if change is None or accepted_qpc < qpc:
            yield dict(sample, outcome='no_unique_correlated_collision')
            continue
        _, collision_qpc, x0, z0, x1, z1, _, _ = change
        motion = vector(point(x0,z0),point(x1,z1))
        if math.hypot(*motion) < 0.1:
            yield dict(sample, outcome='blocked_or_no_displacement')
            continue
        baseline = list({p.source: p for p in before_input}.values())
        baseline.sort()
        if len(baseline) < 2 or not pose(baseline[-1]) or pose(baseline[-1]) != pose(baseline[-2]):
            yield dict(sample, outcome='missing_stationary_player_baseline')
            continue
        lifetime, base = pose(baseline[-1])
        first_unknown = None
        first_moved = None
        for p in visible:
            if p.shown < collision_qpc or p.shown >= end or p.source < frame:
                continue
            receipt = pose(p)
            witness = visibility.get(p.present_qpc)
            if receipt == (lifetime, base):
                require(witness != 'moved', 'visibility evidence contradicts the stationary rendered pose')
                continue
            if witness == 'stationary_or_hidden':
                continue
            if not receipt or receipt[0] != lifetime or not aligned(motion, vector(base, receipt[1])):
                first_unknown = first_unknown or p
                continue
            drawn = receipt[1]
            if math.hypot(*vector(base, drawn)) < 0.1:
                first_unknown = first_unknown or p
                continue
            first_moved = first_moved or p
            if witness != 'moved':
                first_unknown = first_unknown or p
                continue
            elapsed = lambda stamp: float((stamp - qpc) * 1000 / hz)
            earliest = first_unknown or p
            yield dict(sample, collision_source=frame, collision_qpc=collision_qpc,
                       reacting_source=p.source, reacting_present_qpc=p.present_qpc, rendered_pose=drawn,
                       baseline_pose=base, displayed_qpc=str(p.shown), earliest_candidate_source=earliest.source,
                       outcome='bounded_visible_movement' if first_unknown else 'first_visible_movement',
                       lower_ms=elapsed(earliest.shown),
                       upper_ms=elapsed(p.shown))
            break
        else:
            if first_moved:
                yield dict(sample, outcome='displayed_pose_without_visibility_witness', collision_source=frame,
                           reacting_source=first_moved.source, reacting_present_qpc=first_moved.present_qpc,
                           displayed_pose_ms=float((first_moved.shown - qpc) * 1000 / hz))
            else:
                yield dict(sample, outcome='no_correlated_displayed_pose', collision_source=frame,
                           capture_covers_timeout=visible[-1].shown >= end)


def analyze(log, presents, pid, chain, origin, timeout_ms, visibility, bindings=None, tail_range=None, etw=None):
    expected_pid = pid
    pid, hz, events = native_records(log)
    require(pid == expected_pid, 'native journal does not belong to the launched PID')
    if bindings is None:
        bindings = tail_bindings(log, presents, pid, chain, hz, *tail_range, etw)
    visible, bounds = visible_events(presents, pid, chain, hz, bindings)
    require(visibility.keys() <= {p.present_qpc for p in visible} and
            all(v in {'moved', 'stationary_or_hidden'} for v in visibility.values()),
            'visibility evidence does not belong to these displayed frames')
    results = list(trials(events, visible, hz, origin, visibility, timeout_ms))
    return {'pid': pid, 'swapchain': hex(chain), 'qpc_hz': hz, 'input_origin_attested_by_operator': origin,
            'clock': 'SDL dequeue QPC to PresentMon Displayed', 'present_qpc_range': bounds,
            'trials': results, 'source_binding': bindings,
            'outcomes': {name: sum(row['outcome'] == name for row in results)
                         for name in sorted({row['outcome'] for row in results})}}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--native-log', type=Path, required=True)
    parser.add_argument('--presents', type=Path, required=True)
    parser.add_argument('--swapchain',type=address,required=True)
    parser.add_argument('--expect-pid',type=int,required=True)
    parser.add_argument('--origin', choices=('physical-mouse', 'injected-os', 'injected-sdl'), required=True,
                        help='operator-attested origin of the LMB event')
    source = parser.add_mutually_exclusive_group(required=True)
    source.add_argument('--bindings', type=Path, help='independently validated exact-original source bindings')
    source.add_argument('--tail-range', type=int, nargs=2, metavar=('FIRST', 'LAST'),
                        help='exact source boundaries within the traced original display sequence')
    parser.add_argument('--etw-session', type=Path, help='zero-loss session counter samples for --tail-range')
    parser.add_argument('--timeout-ms',type=int,default=400)
    parser.add_argument('--visibility', type=Path,
                        help='reviewed same-run JSON mapping Present_Start QPC to moved or stationary_or_hidden')
    args = parser.parse_args()
    require(1 <= args.timeout_ms <= 3000, 'timeout outside 1..3000 ms')
    require(bool(args.tail_range) == bool(args.etw_session), '--tail-range and --etw-session are required together')
    def lines(path):
        return path.read_text(encoding='utf-8-sig').splitlines() if path else None
    visibility = json.loads(args.visibility.read_text(encoding='utf-8-sig'), object_pairs_hook=list) \
        if args.visibility else []
    visibility_by_qpc = {int(q): v for q, v in visibility}
    require(len(visibility) == len(visibility_by_qpc), 'duplicate visibility Present_Start')
    data = analyze(lines(args.native_log), lines(args.presents), args.expect_pid, args.swapchain,
                   args.origin, args.timeout_ms, visibility_by_qpc,
                   lines(args.bindings), args.tail_range, lines(args.etw_session))
    print(json.dumps(data,indent=2))


if __name__ == '__main__':
    main()
