#!/usr/bin/env python3
"""Join AT1 source identities to a PresentMon capture, without launching Windows.

Capture PresentMon with --qpc_time, display tracking and no --exclude_dropped.
PresentMon 2.6.0 --v1_metrics retains the Dropped column; --track_etw_status
adds loss counters (also check the final session/decoder counters).
TimeInQPC (current) / QPCTime (v1) is the ETW Present_Start timestamp.
CPUStartQPC is CPU frame start, NOT that event, even when both columns exist.

Existing native.log (plain or one native.log in a probe ZIP) may be augmented by
an exact decoder. The ASCII records below describe ONE PID/chain lifetime:
  [native-source-capture] pid=42 swapchain=0xAB qpc_hz=10000000 begin_qpc=123 end_qpc=999 initial_source=0 etw_lost=0
  [native-source-present] present_qpc=456 frame=101
  [native-present-qpc] pid=42 tid=7 frame=101 source=1534 serial=1 begin=450 end=460 frequency=10000000 success=1
  [native-source-dropped] present_qpc=789
  [native-source-output] target=display-1
  [native-source-scanout] present_qpc=456 scanout_qpc=567

The half-open Present_Start slice must be preselected, captured with lead-in
and drained through final display/drop outcomes. No out-of-slice Present may
interleave its display events with those of the slice. etw_lost covers events,
buffers and overflowed presents. Every target Present_Start in the slice needs
one binding to the actual immutable source (same ID on repeats; 0 for other,
e.g. midpoint). Supply either exact DXGI event bindings or QPC brackets from
all call sites for the externally pinned swap chain, not both. Each bracket
must enclose at most one exact Present_Start; an unmatched successful call,
uncovered CSV row, ambiguous overlap, or bracket clipped by the slice rejects
the join. A failed call can have no ETW Present_Start. `source` (diagnostic
context), `tid` and `serial` are not substitutes for the exact event key.
initial_source is the highest original ID already displayed before the slice
(0 only when none), established by pre-roll or a capture from first display;
new source IDs must advance in display order. ACK nanoseconds and [tail] /
[at1-tail] scopes are not bindings. If CSV omits Dropped, every missing display
outcome in a mixed slice needs explicit final not-presented ETW evidence;
NA, successful API return and absence from CSV are not proof of a drop.

PresentMon timings alone are system-reported display changes, not independent
physical scanout. Optional output/scanout records attest a stable, validated
physical output and complete, lossless observation of the slice, with one raw
QPC scanout timestamp for each displayed Present, bound by exact identity on
that output. Not timestamps reconstructed from the CSV, closest IRQs, repeated
refresh edges, or evidence of partial/ambiguous multi-output frames. Physical
statistics use only these timestamps, not PresentMon's rounded latency. This
is GPU output timing, not a measurement of the panel or its physical Hz.

CLI: python tools/compare_source_scanout.py --presents presents.csv --pid 42
     --swapchain 0xAB [--native-log native.log|probe.zip]
"""
from __future__ import annotations

import argparse
from bisect import bisect_left, bisect_right
import csv
from decimal import Decimal
from fractions import Fraction
from itertools import pairwise
import json
from pathlib import Path
import re
from statistics import median
from typing import NamedTuple
from zipfile import BadZipFile, ZipFile


CAPTURE = re.compile(
    r'pid=([0-9]+) swapchain=(0[xX][0-9a-fA-F]+) qpc_hz=([0-9]+) '
    r'begin_qpc=([0-9]+) end_qpc=([0-9]+) initial_source=([0-9]+) etw_lost=([0-9]+)')
RECORDS = {
    '[native-source-capture]': CAPTURE,
    '[native-source-present]': re.compile(r'present_qpc=([0-9]+) frame=([0-9]+)'),
    '[native-present-qpc]': re.compile(
        r'pid=([0-9]+) tid=([0-9]+) frame=([0-9]+) source=([0-9]+) serial=([0-9]+) '
        r'begin=([0-9]+) end=([0-9]+) frequency=([0-9]+) success=([01])'),
    '[native-source-dropped]': re.compile(r'present_qpc=([0-9]+)'),
    '[native-source-output]': re.compile(r'target=([A-Za-z0-9_.:/-]+)'),
    '[native-source-scanout]': re.compile(r'present_qpc=([0-9]+) scanout_qpc=([0-9]+)'),
    '[native-source-ack]': re.compile(r'frame=([0-9]+) nanoseconds=([0-9]+)'),
}
LOSS_COLUMNS = ('etweventslost', 'etwbufferslost', 'overflowedpresents')


class Capture(NamedTuple):
    pid: int
    chain: int
    hz: int
    begin: int
    end: int
    initial: int
    lost: int


class Bracket(NamedTuple):
    pid: int
    tid: int
    frame: int
    source: int
    serial: int
    begin: int
    end: int
    hz: int
    success: int


def integer(value: str) -> int:
    if not re.fullmatch(r'[0-9]+', value):
        raise ValueError(f'invalid unsigned decimal integer: {value!r}')
    return int(value)


def address(value: str) -> int:
    if not re.fullmatch(r'0[xX][0-9a-fA-F]+', value):
        raise ValueError(f'invalid hexadecimal swap chain: {value!r}')
    return int(value, 16)


def insert_once(mapping: dict, key: int, value: int | Decimal | str, label: str) -> None:
    if key in mapping:
        raise ValueError(f'duplicate {label} for present_qpc={key}')
    mapping[key] = value


def native_records(lines):
    capture = target = None
    source, dropped, scanout = {}, {}, {}
    brackets = []
    acks = 0
    for line in lines:
        tag, _, payload = line.rstrip('\r\n').partition(' ')
        if tag not in RECORDS:
            continue
        match = RECORDS[tag].fullmatch(payload)
        if match is None:
            raise ValueError(f'malformed {tag} record')
        if tag == '[native-source-capture]':
            if capture is not None:
                raise ValueError('multiple native-source-capture records')
            pid, chain, hz, begin, end, initial, lost = match.groups()
            capture = Capture(int(pid), address(chain), int(hz), int(begin), int(end), int(initial), int(lost))
            if not all(capture[:4]) or capture.begin >= capture.end:
                raise ValueError('invalid native-source-capture identity, clock or bounds')
        elif tag == '[native-source-output]':
            if target is not None:
                raise ValueError('multiple physical targets; require one validated output')
            target = match[1]
        elif tag == '[native-source-ack]':
            acks += 1
        elif tag == '[native-present-qpc]':
            bracket = Bracket(*map(int, match.groups()))
            if not all((bracket.pid, bracket.tid, bracket.hz, bracket.begin)) or bracket.end < bracket.begin:
                raise ValueError('invalid native-present-qpc bracket')
            brackets.append(bracket)
        else:
            qpc = int(match[1])
            if tag == '[native-source-present]':
                insert_once(source, qpc, int(match[2]), 'source binding')
            elif tag == '[native-source-dropped]':
                insert_once(dropped, qpc, 1, 'dropped outcome')
            else:
                insert_once(scanout, qpc, int(match[2]), 'scanout binding')
    return capture, source, dropped, target, scanout, acks, brackets


def present_rows(lines, pid: int, chain: int, bounds):
    reader = csv.DictReader(lines, strict=True)
    columns = reader.fieldnames or []
    fields = {name.lower(): name for name in columns}
    if len(columns) != len(fields) or not {'processid', 'swapchainaddress'} <= fields.keys():
        raise ValueError('expected unambiguous PresentMon ProcessID and SwapChainAddress columns')
    qpc_fields = {'timeinqpc', 'qpctime'} & fields.keys()
    if len(qpc_fields) > 1:
        raise ValueError('ambiguous PresentMon Present_Start QPC columns')
    qpc_field = next(iter(qpc_fields), None)
    has_display = 'msuntildisplayed' in fields
    outcomes, outside_display = {}, {}
    seen = set()
    observed = 0
    loss = False
    for row in reader:
        if None in row or any(value is None for value in row.values()):
            raise ValueError(f'incomplete PresentMon CSV row at line {reader.line_num}')
        loss |= any(integer(row[fields[field]]) > 0 for field in LOSS_COLUMNS if field in fields)
        if integer(row[fields['processid']]) != pid or address(row[fields['swapchainaddress']]) != chain:
            continue
        qpc = integer(row[fields[qpc_field]]) if qpc_field else reader.line_num
        if not qpc:
            raise ValueError('zero Present_Start QPC')
        if qpc in seen:
            raise ValueError(f'duplicate PresentMon present for present_qpc={qpc}')
        seen.add(qpc)
        dropped = row[fields['dropped']] if 'dropped' in fields else '0'
        if dropped not in {'0', '1'}:
            raise ValueError(f'invalid PresentMon Dropped flag: {dropped!r}')
        latency = row[fields['msuntildisplayed']] if has_display else 'NA'
        if latency == 'NA':
            outcome = 'dropped' if dropped == '1' else 'unknown'
        elif re.fullmatch(r'[0-9]+(?:\.[0-9]+)?', latency):
            ms = Decimal(latency)
            if dropped == '1' and ms:
                raise ValueError('PresentMon row marked Dropped has nonzero display latency')
            outcome = 'dropped' if dropped == '1' else (ms if ms else 'unknown')
        else:
            raise ValueError(f'invalid PresentMon MsUntilDisplayed: {latency!r}')
        if bounds is not None and qpc_field and not bounds[0] <= qpc < bounds[1]:
            if isinstance(outcome, Decimal):
                outside_display[qpc] = outcome
            continue
        observed += isinstance(outcome, Decimal)
        outcomes[qpc] = outcome
    return outcomes, observed, bool(qpc_field), has_display, loss, outside_display


def bracket_sources(rows, brackets, capture: Capture):
    keys = sorted(rows)
    source = {}
    for b in brackets:
        if b.pid != capture.pid or b.end < capture.begin or b.begin >= capture.end:
            continue
        if b.hz != capture.hz:
            return {}, 'bracket_qpc_frequency_differs'
        if b.begin < capture.begin or b.end >= capture.end:
            return {}, 'bracket_crosses_capture_boundary'
        first = bisect_left(keys, b.begin)
        after = bisect_right(keys, b.end)
        if after == first:
            if b.success:
                return {}, 'unmatched_successful_present_bracket'
            continue
        qpc = keys[first]
        if after - first != 1 or qpc in source:
            return {}, 'ambiguous_present_brackets'
        if not b.success and isinstance(rows[qpc], Decimal):
            return {}, 'failed_present_bracket_has_display_event'
        source[qpc] = b.frame
    return source, None


def ordered_display(times):
    ordered = sorted(times, key=times.__getitem__)
    if any(times[a] == times[b] for a, b in pairwise(ordered)):
        raise ValueError('ambiguous simultaneous display events on selected swap chain')
    return ordered


def summarize(ordered, times, source, initial: int, hz: int) -> dict:
    latest = initial
    novel = []
    repeats = other = 0
    for key in ordered:
        frame = source[key]
        if not frame:
            other += 1
        elif frame == latest:
            repeats += 1
        elif frame < latest:
            raise ValueError('nonmonotonic original source identity in display order')
        else:
            latest = frame
            novel.append(key)
    gaps = sorted((Fraction(times[b] - times[a]) * 1000 / hz, source[a], source[b])
                  for a, b in pairwise(novel))
    values = [gap for gap, _, _ in gaps]
    n = len(values)
    return {
        'unique_sources': len(novel), 'repeat_presents': repeats, 'other_presents': other,
        'first_source_id': source[novel[0]] if novel else None,
        'last_source_id': source[novel[-1]] if novel else None,
        'intervals': n, 'p50_ms': float(median(values)) if n else None,
        'p95_ms': float(values[(95 * n - 1) // 100]) if n else None,
        'p99_ms': float(values[(99 * n - 1) // 100]) if n else None,
        'max_ms': float(values[-1]) if n else None,
        'over_20_ms': sum(ms > 20 for ms in values),
        'over_50_ms': sum(ms > 50 for ms in values),
        'worst_intervals': [{'from_source': a, 'to_source': b, 'ms': float(ms)}
                            for ms, a, b in reversed(gaps[-5:])],
    }


def analyze(csv_lines, native_lines, pid: int, chain: int) -> dict:
    if pid <= 0 or chain <= 0:
        raise ValueError('positive PID and swap-chain address required')
    capture, source, drops, target, scanout, acks, brackets = native_records(native_lines)
    if capture and capture[:2] != (pid, chain):
        raise ValueError('native-source-capture PID/swap chain differs from requested target')
    bounds = capture[3:5] if capture else None
    rows, observed, has_qpc, has_display, loss, outside = present_rows(csv_lines, pid, chain, bounds)
    blockers = []
    report = {'status': 'insufficient_evidence', 'pid': pid, 'swapchain': hex(chain),
              'present_qpc_range': bounds, 'source_ack_events': acks, 'presentmon_rows': len(rows),
              'presentmon_rows_with_display_event': observed, 'blockers': blockers,
              'dropped_presents': None, 'source_ids_not_displayed_in_slice': None,
              'presentmon_display': None, 'physical_output': target, 'physical_scanout': None}
    if not capture:
        blockers.append('missing_source_capture')
    if not has_qpc:
        blockers.append('missing_exact_present_qpc')
    if not has_display:
        blockers.append('missing_display_tracking_columns')
    if loss or (capture and capture.lost):
        blockers.append('etw_loss')
    if not rows:
        blockers.append('no_target_rows')
    if scanout and has_display and not observed:
        blockers.append('scanout_without_presentmon_display')
    if rows and has_display and not observed and not scanout and 'etw_loss' not in blockers:
        report['status'] = 'no_display_events'
    if blockers or capture is None:
        return report

    if brackets:
        if source:
            raise ValueError('use either exact bindings or native-present-qpc brackets, not both')
        source, bracket_error = bracket_sources(rows, brackets, capture)
        if bracket_error:
            blockers.append(bracket_error)
            return report
    hz, initial = capture.hz, capture.initial
    if rows.keys() != source.keys() or not drops.keys() <= rows.keys():
        blockers.append('source_present_keys_differ')
        return report
    if any(isinstance(rows[q], Decimal) for q in drops):
        raise ValueError('final dropped outcome conflicts with PresentMon display timestamp')
    if any(outcome == 'unknown' and q not in drops for q, outcome in rows.items()):
        if observed:
            blockers.append('unresolved_display_outcomes')
        return report
    display = {q: Decimal(q) + ms * hz / 1000 for q, ms in rows.items() if isinstance(ms, Decimal)}
    if display:
        first, last = min(display.values()), max(display.values())
        if any((q < capture.begin and q + ms * hz / 1000 >= first)
               or (q >= capture.end and q + ms * hz / 1000 <= last) for q, ms in outside.items()):
            blockers.append('outside_present_crosses_display_boundary')
            return report
    report['dropped_presents'] = len(rows) - len(display)
    report['source_ids_not_displayed_in_slice'] = sorted(set(source.values()) - {0} - {source[q] for q in display})
    if not display:
        return report
    ordered = ordered_display(display)
    report['presentmon_display'] = summarize(ordered, display, source, initial, hz)
    report['status'] = 'presentmon_display_only'
    if not report['presentmon_display']['intervals']:
        blockers.append('too_few_novel_source_intervals')
        report['status'] = 'insufficient_evidence'
    if not target:
        blockers.append('missing_validated_physical_output')
    elif display.keys() != scanout.keys():
        blockers.append('scanout_present_keys_differ')
    elif any(scanout[q] < q for q in scanout) or ordered_display(scanout) != ordered:
        blockers.append('inconsistent_physical_scanout')
    elif not blockers:
        report['physical_scanout'] = summarize(ordered, scanout, source, initial, hz)
        report['status'] = 'physical_scanout'
    return report


def native_log(path: Path):
    if path.suffix.lower() == '.zip':
        with ZipFile(path) as archive:
            entries = [entry for entry in archive.infolist() if Path(entry.filename).name == 'native.log']
            if len(entries) != 1:
                raise ValueError('expected exactly one native.log in probe ZIP')
            with archive.open(entries[0]) as lines:
                yield from (line.decode('utf-8', errors='replace') for line in lines)
    else:
        with path.open(encoding='utf-8-sig', errors='replace') as lines:
            yield from lines


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--presents', type=Path, required=True)
    parser.add_argument('--native-log', type=Path)
    parser.add_argument('--pid', type=int, required=True)
    parser.add_argument('--swapchain', type=address, required=True)
    args = parser.parse_args()
    try:
        with args.presents.open(newline='', encoding='utf-8-sig') as csv_lines:
            report = analyze(csv_lines, native_log(args.native_log) if args.native_log else (), args.pid, args.swapchain)
    except (OSError, ValueError, csv.Error, BadZipFile) as error:
        report = {'status': 'invalid_evidence', 'error': str(error)}
    print(json.dumps(report, indent=2))
    return 2 if report['status'] in {'invalid_evidence', 'insufficient_evidence'} else 0


if __name__ == '__main__':
    raise SystemExit(main())
