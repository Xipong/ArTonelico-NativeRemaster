#!/usr/bin/env python3
"""Compare existing native frame logs, without launching a game or changing settings.

Input is frame-timing.txt or the probe-evidence.zip that contains it. Percentiles
use nearest rank. CPU is summed process CPU, NOT GPU time or a wall remainder.
The logged audio_ms is queued sound duration, not audio processing cost.
"""
from __future__ import annotations
import argparse
import hashlib
import json
from itertools import islice, pairwise
import math
from pathlib import Path
import re
import statistics
from typing import IO, NamedTuple
import zipfile

COLUMNS = ('frame', 'wall_ms', 'cpu_ms', 'wait_window_ms', 'wait_sound_ms',
           'shapes', 'audio_ms')
ARCHIVED_COLUMNS = (*COLUMNS[:-1], 'interpreted', COLUMNS[-1])
INTEGER_COLUMNS = {'frame', 'shapes', 'interpreted'}
STRICT_ROUTE_LIMIT_NS = 18_000_000
NS_PER_MS = 1_000_000
STOCK_SOURCE_HZ = 60.0
STOCK_P99_MS = 16.75
STOCK_MIN_INTERVALS = 1000


def load(path: Path) -> dict[int, dict]:
    if path.suffix.lower() == '.zip':
        with zipfile.ZipFile(path) as archive:
            members = [n for n in archive.namelist() if Path(n).name == 'frame-timing.txt']
            if len(members) != 1:
                raise ValueError('exactly one frame-timing.txt required: '+str(path))
            text = archive.read(members[0]).decode('utf-8')
    else:
        text = path.read_text(encoding='utf-8')
    lines = text.splitlines()
    columns = tuple(lines[0].split()) if lines else ()
    if columns not in (COLUMNS, ARCHIVED_COLUMNS):
        raise ValueError('unexpected frame-log header: '+str(path))
    rows = {}
    for line in lines[1:]:
        fields = line.split()
        if len(fields) != len(columns):
            raise ValueError('incomplete frame row: '+line)
        row = {key: (int(value) if key in INTEGER_COLUMNS else float(value))
               for key, value in zip(columns, fields)}
        if any(not math.isfinite(v) or v < 0 for v in row.values()) or row['frame'] == 0:
            raise ValueError('invalid frame metrics: '+line)
        frame = row['frame']
        if frame in rows or (rows and frame != next(reversed(rows))+1):
            raise ValueError('duplicate/noncontiguous frame: '+str(frame))
        rows[frame] = row
    if not rows:
        raise ValueError('no frame samples')
    return rows


def summarize(rows: dict[int, dict], start: int, end: int) -> dict:
    selected = [row for frame, row in rows.items() if start <= frame <= end]
    if not selected:
        raise ValueError('empty requested frame range')
    wall = sorted(row['wall_ms'] for row in selected)
    count = len(selected)
    return {
        'first_frame': selected[0]['frame'], 'last_frame': selected[-1]['frame'],
        'samples': count,
        'wall_median_ms': statistics.median(wall),
        'wall_p95_ms': wall[math.ceil(count*.95)-1],
        'wall_p99_ms': wall[math.ceil(count*.99)-1],
        'wall_p999_ms': wall[math.ceil(count*.999)-1],
        'wall_max_ms': wall[-1],
        'wall_total_ms': sum(wall),
        'process_cpu_total_ms': sum(row['cpu_ms'] for row in selected),
        'wait_window_total_ms': sum(row['wait_window_ms'] for row in selected),
        'wait_sound_total_ms': sum(row['wait_sound_ms'] for row in selected),
        'over_20_ms': sum(ms > 20 for ms in wall),
        'over_25_ms': sum(ms > 25 for ms in wall),
        'at_least_33_ms': sum(ms >= 33 for ms in wall),
        'over_33_33_ms': sum(ms > 1000/30 for ms in wall),
        'over_50_ms': sum(ms > 50 for ms in wall),
        'over_100_ms': sum(ms > 100 for ms in wall),
        'shapes': sum(row['shapes'] for row in selected),
        **({'interpreted': sum(row['interpreted'] for row in selected)}
           if all('interpreted' in row for row in selected) else {}),
    }


def native_log(archive: zipfile.ZipFile) -> IO[bytes]:
    names = [name for name in archive.namelist() if Path(name).name == 'native.log']
    if len(names) != 1:
        raise ValueError('exactly one native.log required: '+str(archive.filename))
    return archive.open(names[0])


def pipeline_run(path: Path, mode: str) -> tuple[dict, dict, list[tuple[int, int]]]:
    """Verify independently measured CPU process time and opt-in GPU queue batches."""
    with zipfile.ZipFile(path) as archive, native_log(archive) as log:
        run = json.loads(archive.read('public-probe.json'))
        lines = [line.rstrip() for line in log if line.startswith(b'[at1-gpu-queue]')]
    instrument = run.get('pipeline_timing') or {}
    private = run.get('private_launch') or {}
    if (instrument.get('mode') != mode or not instrument.get('adapter') or run.get('exit_code') != 0 or
            run.get('evidence_error') or
            run.get('requested_frames') != run.get('observed_frames') or run.get('speed_limiter') != 'enabled' or
            any(run.get(key) for key in ('capture', 'presented_frames', 'motion_witness', 'scene_audit'))):
        raise ValueError(f'{path}: expected a completed {mode} pipeline run with paced PLAYER and no captures')
    events, overflow, status = load_source_ack_trace(path)
    if overflow or status != 'complete' or len(events) < 2:
        raise ValueError(f'{path}: incomplete source ACK journal')
    metrics = {'sha256': run['runner_sha256'], 'source_presents': len(events)}
    if mode == 'cpu':
        if lines or not private.get('cpu_times_valid') or private.get('cpu_seconds', 0) <= 0:
            raise ValueError(f'{path}: ordinary path must report Windows process CPU with HAL timestamps disabled')
        metrics.update(process_cpu_seconds=private['cpu_seconds'], process_wall_seconds=private['wall_seconds'])
    else:
        header = re.fullmatch(rb'\[at1-gpu-queue\] begin samples=(\d+) period_ns=([0-9.eE+-]+)', lines[0]) if lines else None
        footer = re.fullmatch(rb'\[at1-gpu-queue\] end samples=(\d+)', lines[-1]) if lines else None
        if (not header or not footer or not 0 < float(header[2]) < 1e6 or
                int(header[1]) != len(lines) - 2 or int(footer[1]) != len(lines) - 2 or len(lines) <= 2):
            raise ValueError(f'{path}: complete native timestamp journal required')
        samples = []
        last_submit = 0
        for line in lines[1:-1]:
            row = re.fullmatch(rb'\[at1-gpu-queue\] submit=(\d+) elapsed_ns=(\d+)', line)
            if not row or int(row[1]) <= last_submit or int(row[2]) > 10**10:
                raise ValueError(f'{path}: unordered or invalid GPU queue sample')
            last_submit = int(row[1])
            samples.append(int(row[2]) / NS_PER_MS)
        count = len(samples)
        elapsed = math.fsum(samples)
        if elapsed <= 0:
            raise ValueError(f'{path}: all native GPU timings were zero')
        samples.sort()
        metrics.update(gpu_submits=count, gpu_queue_sum_ms=elapsed,
                       gpu_queue_ms_per_ee_frame=elapsed / run['observed_frames'],
                       gpu_submit_p50_ms=samples[math.ceil(count * .50) - 1],
                       gpu_submit_p95_ms=samples[math.ceil(count * .95) - 1],
                       gpu_submit_p99_ms=samples[math.ceil(count * .99) - 1],
                       gpu_submit_max_ms=samples[-1])
    settings = {key: value for key, value in instrument.items() if key != 'mode'}
    settings.update(gpu_backend=run['gpu_backend']['actual'], frames=run['observed_frames'],
                    surface=run['surface_presentation'], presentation=run['presentation_settings'],
                    audio=run['audio_output'], language=run['language'], hd_disabled=run['hd_disabled'],
                    resource_pack_sha256=(run['resource_pack'] or {}).get('sha256'),
                    qa_card_seed_sha256=run['qa_card_seed_sha256'])
    return settings, metrics, events


def compare_pipeline(cpu_paths: dict[str, Path], gpu_paths: dict[str, Path]) -> dict:
    settings, runs = None, {}
    for label, cpu in cpu_paths.items():
        cpu_settings, cpu_metrics, cpu_events = pipeline_run(cpu, 'cpu')
        gpu_settings, gpu_metrics, gpu_events = pipeline_run(gpu_paths[label], 'gpu')
        if cpu_settings != gpu_settings or (settings is not None and cpu_settings != settings):
            raise ValueError('pipeline A/B workload, adapter, or presentation settings differ')
        if cpu_metrics['sha256'] != gpu_metrics['sha256']:
            raise ValueError(f'{label}: CPU and GPU runs must use the very same executable')
        settings = cpu_settings
        runs[label] = {
            'cpu': cpu_metrics,
            'gpu': gpu_metrics,
            'cpu_source_acks': summarize_source_acks(cpu_events, cpu_events[0][0], cpu_events[-1][0]),
            'gpu_source_acks': summarize_source_acks(gpu_events, gpu_events[0][0], gpu_events[-1][0]),
        }
    return {'gpu_scope': 'sum of native timestamp spans over submitted uploads, work and transitions',
            'cpu_scope': 'whole PLAYER process plus successful application source present cadence',
            'capture_scope': 'GPU timing inserts timestamp lists; CPU and cadence acceptance use separate runs',
            'settings': settings, 'runs': runs}


def load_source_ack_trace(path: Path) -> tuple[list[tuple[int, int]], bool, str]:
    """Successful application presents of a tracked source, not ETW or scanout."""
    overflow = False
    journal = 'absent'
    with zipfile.ZipFile(path) as archive:
        with native_log(archive) as log:
            events = []
            for line in log:
                if line.startswith(b'[native-source-ack-route]'):
                    marker = line.rstrip(b'\r\n')
                    end = re.fullmatch(rb'\[native-source-ack-route\] end records=(\d+)', marker)
                    if marker == b'[native-source-ack-route] begin' and journal == 'absent' and not events:
                        journal = 'open'
                    elif end and journal == 'open' and int(end[1]) == len(events):
                        journal = 'complete'
                    else:
                        journal = 'invalid'
                if line.startswith(b'[native-source-ack-overflow]'):
                    overflow = True
                if not line.startswith(b'[native-source-ack]'):
                    continue
                entry = re.fullmatch(rb'\[native-source-ack\] frame=(\d+) nanoseconds=(\d+)', line.rstrip(b'\r\n'))
                if not entry:
                    raise ValueError('malformed native source acknowledgement')
                if journal == 'complete':
                    journal = 'invalid'
                events.append((int(entry[1]), int(entry[2])))
    return events, overflow, journal


def load_source_acks(path: Path) -> list[tuple[int, int]]:
    events, _, _ = load_source_ack_trace(path)
    if not events:
        raise ValueError('no native source acknowledgements: '+str(path))
    return events


class MotionPresent(NamedTuple):
    before: int
    after: int
    slot: int
    deadline: int
    shown: int


class MotionTrace(NamedTuple):
    samples: list[MotionPresent]
    total: int | None
    held_receipts: list[tuple[int, MotionPresent]]


def load_motion_presents(path: Path) -> MotionTrace:
    fields = rb'before=([0-9]+) after=([0-9]+) slot=([0-9]+) deadline_ns=([0-9]+) shown_ns=([0-9]+)'
    sample = re.compile(rb'\[motion-output\] hz=[0-9]+ ' + fields)
    held = re.compile(rb'\[motion-output\] held=([0-9]+) ' + fields)
    completed = re.compile(rb'\[motion-output\] source=[0-9]+ admitted=[0-9]+ refused=[0-9]+ '
                           rb'interior=([0-9]+)(?: .*)?')
    samples, held_receipts = [], []
    total = None
    with zipfile.ZipFile(path) as archive, native_log(archive) as log:
        for line in log:
            if line.startswith(b'[motion-output] hz='):
                row = sample.fullmatch(line.rstrip(b'\r\n'))
                if not row:
                    raise ValueError('malformed successful motion present')
                samples.append(MotionPresent(*map(int, row.groups())))
            elif line.startswith(b'[motion-output] held='):
                row = held.fullmatch(line.rstrip(b'\r\n'))
                if not row:
                    raise ValueError('malformed successful held source receipt')
                held_receipts.append((int(row[1]), MotionPresent(*map(int, row.groups()[1:]))))
            elif line.startswith(b'[motion-output] source='):
                row = completed.fullmatch(line.rstrip(b'\r\n'))
                if not row or total is not None:
                    raise ValueError('malformed or duplicate motion shutdown summary')
                total = int(row[1])
    return MotionTrace(samples, total, held_receipts)


def summarize_motion_presents(source_trace: tuple[list[tuple[int, int]], bool, str],
                              motion_trace: MotionTrace, first: int, last: int) -> dict:
    acks, overflow, journal = source_trace
    events, total, held_receipts = motion_trace
    originals = {}
    for token, time in sorted(acks, key=lambda event: event[1]):
        originals.setdefault(token, time)

    keys = {(sample.before, sample.after, sample.slot) for sample in events}
    recorded = set(events)
    invalid = (journal == 'invalid' or len(keys) != len(events) or (total is not None and len(events) > total) or
               any(not (0 < s.before and s.after-s.before in (1, 2) and 1 <= s.slot <= 11 and
                        0 < s.deadline <= s.shown) for s in events))
    held = {}
    for token, sample in held_receipts:
        if (token != sample.before+1 or sample.after != token+1 or sample not in recorded or
                token in held or token in originals):
            invalid = True
        else:
            held[token] = sample.shown

    sources = {token: time for token, time in originals.items() if first <= token <= last}
    held_in_range = {token: time for token, time in held.items() if first <= token <= last}
    markers = sources | held_in_range
    marker_times = [markers[token] for token in sorted(markers)]
    invalid |= bool(marker_times and marker_times[0] <= 0) or any(a >= b for a, b in pairwise(marker_times))
    # A held first/last marker may bound only part of its world interval.
    # Include its bracketing originals for validation, not as extra presents.
    left = first-int(first in held_in_range)
    right = last+int(last in held_in_range)
    samples = [s for s in events if left <= s.before and s.after <= right]
    missing_pair = False
    for sample in samples:
        if sample.before not in originals or sample.after not in originals:
            missing_pair = True
        elif not originals[sample.before] < sample.shown < originals[sample.after]:
            invalid = True
    samples = [s for s in samples if markers.get(first, 0) <= s.shown <= markers.get(last, math.inf)]
    times = sorted([*sources.values(), *(sample.shown for sample in samples)])
    invalid |= len(set(times)) != len(times)
    complete = (not invalid and not missing_pair and not overflow and journal == 'complete' and
                total == len(events) and first < last and first in markers and last in markers)
    gaps = sorted((b-a)/NS_PER_MS for a, b in pairwise(times)) if complete else []
    n = len(gaps)
    span = markers[last] - markers[first] if complete else None
    source_span = max(sources.values()) - min(sources.values()) if complete and len(sources) >= 2 else None
    source_cadence = summarize_source_acks(list(markers.items()), first, last) if complete else None
    if source_cadence is not None:
        source_cadence['scope'] = 'successful application source presents and exact held-source receipts'

    def low(fraction: float) -> float | None:
        return 1000./statistics.mean(gaps[-math.ceil(n*fraction):]) if n else None

    return {
        'scope': 'successful application presents, not physical scanout or a pixel-uniqueness comparison',
        'status': 'invalid' if invalid else 'complete' if complete else 'incomplete',
        'source_journal': journal, 'source_overflow': overflow,
        'motion_logged_route': len(events), 'motion_reported_route': total,
        'source_presents': len(sources), 'motion_presents': len(samples),
        'held_source_receipts': len(held_in_range), 'accounted_source_tokens': len(markers),
        'source_cadence': source_cadence,
        'missing_motion_endpoint_ack': missing_pair,
        'source_hz': (len(sources)-1)*1e9/source_span if source_span else None,
        'distinct_hz': n*1e9/span if span else None,
        'p50_ms': statistics.median(gaps) if n else None,
        'p95_ms': gaps[math.ceil(n*.95)-1] if n else None,
        'p99_ms': gaps[math.ceil(n*.99)-1] if n else None,
        'p999_ms': gaps[math.ceil(n*.999)-1] if n else None,
        'max_ms': gaps[-1] if n else None,
        'over_25_ms': sum(ms > 25 for ms in gaps),
        'at_least_33_ms': sum(ms >= 33 for ms in gaps),
        'one_percent_low_hz': low(.01),
        'point_one_percent_low_hz': low(.001),
    }



def source_ack_intervals(
    events: list[tuple[int, int]], first: int, last: int,
) -> tuple[set[int], int, list[tuple[int, int, int]]]:
    # The renderer and submit worker can complete logging in a different
    # order. Clock values refer to the same monotonic clock in one process.
    ordered = sorted((time, frame) for frame, time in events if first <= frame <= last)
    seen = set()
    unique = []
    repeats = 0
    for time, frame in ordered:
        if frame in seen:
            repeats += 1
            continue
        if not time or (unique and (time <= unique[-1][0] or frame <= unique[-1][1])):
            raise ValueError('nonmonotonic novel source acknowledgement')
        unique.append((time, frame))
        seen.add(frame)
    # Do not drop a long gap just because the source ID jumped: the viewer
    # was still seeing stale content between these two presentations.
    longest = sorted((b-a, fa, fb) for (a, fa), (b, fb) in pairwise(unique))
    return seen, repeats, longest


def summarize_source_acks(events: list[tuple[int, int]], first: int, last: int) -> dict:
    seen, repeats, longest = source_ack_intervals(events, first, last)
    gaps = [ns / NS_PER_MS for ns, _, _ in longest]
    n = len(longest)
    span_ns = sum(ns for ns, _, _ in longest)
    return {
        'scope': 'application source acknowledgements; not physical scanout',
        'observed_sources': len(seen), 'repeated_ack_events': repeats,
        'first_observed': min(seen, default=None), 'last_observed': max(seen, default=None),
        'missing_sources': sorted(set(range(first, last + 1)) - seen),
        'both_endpoints_covered': first in seen and last in seen,
        'intervals': n, 'median_ms': statistics.median(gaps) if n else None,
        'source_hz': n * 1e9 / span_ns if span_ns else None,
        'p95_ms': gaps[math.ceil(n*.95)-1] if n else None, 'p99_ms': gaps[math.ceil(n*.99)-1] if n else None,
        'p999_ms': gaps[math.ceil(n*.999)-1] if n else None,
        'max_ms': gaps[-1] if n else None, 'over_20_ms': sum(ms > 20 for ms in gaps),
        'over_25_ms': sum(ms > 25 for ms in gaps),
        'at_least_33_ms': sum(ms >= 33 for ms in gaps),
        'over_50_ms': sum(ms > 50 for ms in gaps),
        'worst_intervals': [
            {'previous': fa, 'next': fb, 'gap_ms': ns / NS_PER_MS, 'unseen_sources': fb-fa-1}
            for ns, fa, fb in reversed(longest[-5:])
        ],
    }


def strict_route_budget(events: list[tuple[int, int]], first: int, last: int, *, overflow: bool, journal: str,
                        limit_ns: int = STRICT_ROUTE_LIMIT_NS) -> dict:
    seen, repeats, longest = source_ack_intervals(events, first, last)
    missing = last - first + 1 - len(seen)
    violations = sum(ns >= limit_ns for ns, _, _ in longest)
    incomplete = journal != 'complete' or missing or repeats or overflow or not longest
    return {
        'status': 'incomplete' if incomplete else ('over_budget' if violations else 'passed'),
        'observed_sources': len(seen),
        'first_observed': min(seen, default=None), 'last_observed': max(seen, default=None),
        'missing_source_count': missing,
        'missing_sources_sample': list(islice((frame for frame in range(first, last + 1) if frame not in seen), 10)),
        'repeated_ack_events': repeats,
        'trace_journal': journal,
        'trace_overflow': overflow,
        'intervals': len(longest),
        'max_ns': longest[-1][0] if longest else None,
        'max_ms': longest[-1][0] / NS_PER_MS if longest else None,
        'at_or_over_limit_intervals': violations,
        'worst_intervals': [
            {'previous': fa, 'next': fb, 'gap_ns': ns, 'gap_ms': ns / NS_PER_MS, 'unseen_sources': fb-fa-1}
            for ns, fa, fb in reversed(longest[-5:])
        ],
    }


def load_route_phases(path: Path) -> tuple[list[dict], str, int]:
    """Read existing sparse CPU-side journal, never infer absence means zero cost."""
    event = re.compile(rb'\[route-step\] phase=([!-~]+) route=([!-~]+) frame=(\d+) '
                       rb'commands=(\d+) queued=(\d+) begin=(-?\d+) end=(-?\d+)')
    footer = re.compile(rb'\[route-steps\] records=(\d+) dropped=(\d+)')
    phases = []
    dropped = 0
    state = 'absent'
    with zipfile.ZipFile(path) as archive:
        with native_log(archive) as log:
            for line in log:
                if line.startswith(b'[route-step]'):
                    m = event.fullmatch(line.rstrip(b'\r\n'))
                    if not m or len(phases)>=4096:
                        raise ValueError('malformed or oversized route phase journal')
                    frame, commands, queued, start, end = map(int,m.groups()[2:])
                    if end < start:
                        raise ValueError('route phase ends before it begins')
                    if state != 'invalid':
                        state = 'partial' if state in ('absent', 'partial') else 'invalid'
                    phases.append({'phase':m[1].decode('ascii'), 'route':m[2].decode('ascii'),
                                   'context_frame':frame, 'commands':commands, 'queued':queued,
                                   'begin_ns':start, 'end_ns':end})
                elif line.startswith(b'[route-steps]'):
                    m = footer.fullmatch(line.rstrip(b'\r\n'))
                    if not m or state not in ('absent', 'partial') or int(m[1]) != len(phases):
                        state = 'invalid'
                    else:
                        dropped = int(m[2])
                        state = 'truncated' if dropped else 'complete'
    return phases, state, dropped


def attach_route_phases(report: dict, events: list[tuple[int, int]], path: Path) -> None:
    phases, state, dropped = load_route_phases(path)
    report['phase_journal'] = {'status':state, 'records':len(phases), 'dropped':dropped,
                               'scope':'sparse CPU-side phases on the same monotonic clock; not GPU execution'}
    if state in ('absent','invalid'):
        return
    first_time = {}
    for token,time in events:
        first_time[token] = min(time,first_time.get(token,time))
    for gap in report['worst_intervals']:
        first, last = first_time[gap['previous']], first_time[gap['next']]
        clips = []
        for entry in phases:
            start, end = max(first,entry['begin_ns']), min(last,entry['end_ns'])
            if start < end:
                clips.append((start,end,entry))
        # A nested finish/poll can overlap drain. Count the union, not a
        # sum of phases. This does not assert causality or total CPU/GPU work.
        covered = 0
        right = first
        for start,end,_ in sorted(clips,key=lambda c:(c[0],c[1])):
            covered += max(0,end-max(right,start))
            right = max(right,end)
        clipped = sorted(clips,key=lambda c:c[1]-c[0],reverse=True)
        gap['recorded_phase_coverage_ns'] = covered
        gap['phase_overlap_count'] = len(clips)
        gap['largest_phase_overlaps'] = [dict(entry, overlap_ns=end-start)
                                         for start,end,entry in clipped[:8]]


def app_budget(report: dict, *, max_gap_ms: float | None = None, p99_limit_ms: float = 20,
               require_complete_trace: bool = False) -> dict:
    """Judge one preselected active window, not scanout or release readiness."""
    median_limit = 25
    invalid_trace = require_complete_trace and (report['trace_journal'] != 'complete' or
                                                report['trace_overflow'] or report['repeated_ack_events'])
    if invalid_trace or report['missing_sources'] or not report['both_endpoints_covered'] or not report['intervals']:
        status = 'incomplete'
    elif (report['median_ms'] > median_limit or report['p99_ms'] > p99_limit_ms or
          (max_gap_ms is not None and report['max_ms'] > max_gap_ms)):
        status = 'over_budget'
    else:
        status = 'passed'
    return {'scope': 'one active window at the application boundary only',
            'status': status, 'median_limit_ms': median_limit, 'p99_limit_ms': p99_limit_ms,
            'max_gap_limit_ms': max_gap_ms}


def motion_budget(report: dict, expected_tokens: int, min_hz: float, p99_ms: float) -> dict:
    if report['status'] != 'complete' or report['accounted_source_tokens'] != expected_tokens:
        status = 'incomplete'
    elif report['distinct_hz'] < min_hz or report['p99_ms'] > p99_ms:
        status = 'over_budget'
    else:
        status = 'passed'
    return {'status': status, 'min_distinct_hz': min_hz, 'max_p99_ms': p99_ms,
            'expected_source_tokens': expected_tokens}


def exact_qhd_settings(run: dict, text: str) -> tuple[dict, list[str]]:
    """Use observed native raster and adapter, not only CLI requests."""
    reasons = []
    adapters = {line for line in text.splitlines()
                if line.startswith('[gpu] ') and (' on Vulkan' in line or ' on Direct3D 12' in line)}
    adapter = run.get('adapter')
    if not isinstance(adapter, str) or adapters != {adapter} or not re.search(r'\bRX\s+6800\s+XT\b', adapter, re.I):
        reasons.append('observed RX 6800 XT required')
    rasters = set(tuple(map(int, row)) for row in re.findall(
        r'^\[video\] native PC scene: render (\d+)%, fitted (\d+)x(\d+), raster target (\d+)x(\d+)\r?
    """Use the existing PLAYER probe receipt, not a filename claiming 'stock'."""
    reasons = []
    with zipfile.ZipFile(path) as archive:
        receipts = [name for name in archive.namelist() if Path(name).name == 'public-probe.json']
        if len(receipts) != 1:
            return {'status': 'incomplete', 'reasons': ['one public-probe.json required'], 'settings': None}
        run = json.loads(archive.read(receipts[0]))
        with native_log(archive) as log:
            text = log.read().decode('utf-8')
    presentation = run.get('presentation_settings', {})
    if (presentation.get('requested_cap') != 60 or presentation.get('requested_motion_hz') != 0 or
            presentation.get('motion_grid_hz') != 0 or run.get('interpolation_hz', {}).get('planned') != 0):
        reasons.append('60 Hz cap and disabled interpolation must be observed')
    if run.get('speed_limiter') != 'enabled' or '[pace] PS2_NO_LIMIT is set:' in text:
        reasons.append('normal simulation pacing required')
    if run.get('audio_output', {}).get('requested') != 'normal':
        reasons.append('normal audio required')
    if run.get('hd_disabled') is not True or run.get('resource_pack') is not None:
        reasons.append('original resources must be selected with --no-hd')
    if run.get('renderer') != 'native' or run.get('exit_code') != 0 or run.get('evidence_error') or run.get('native_failure_lines'):
        reasons.append('a successful native PLAYER probe required')
    if any(run.get(key) for key in ('capture', 'presented_frames', 'motion_witness', 'scene_audit')):
        reasons.append('timing must be recorded separately from visual readback and scene audit')
    rasters = sorted(set(tuple(map(int, match)) for match in re.findall(
        r'^\[video\] native PC scene: render (\d+)%, fitted (\d+)x(\d+), raster target (\d+)x(\d+)\r?$', text, re.M)))
    if not rasters or any(row[0] < 100 for row in rasters) or '[video-live]' in text:
        reasons.append('unchanged native raster at 100 percent or higher required')
    settings = {
        'raster': rasters, 'language': run.get('language'),
        'gpu_backend': run.get('gpu_backend', {}).get('actual'),
        'present_mode': run.get('surface_presentation', {}).get('actual_mode'),
        'latency_hint': run.get('surface_presentation', {}).get('actual_latency_hint'),
        'audio_driver': run.get('audio_output', {}).get('driver'),
        'card_seed_sha256': run.get('qa_card_seed_sha256'),
    }
    if not settings['gpu_backend'] or not settings['present_mode'] or not settings['audio_driver']:
        reasons.append('actual GPU, presentation and audio settings required')
    return {'status': 'incomplete' if reasons else 'complete', 'reasons': reasons, 'settings': settings}


def qhd_capture_evidence(path: Path, timing_run: dict, bounds: list[tuple[int, int]], *, motion: bool) -> dict:
    """Check capture provenance, not visual equivalence or physical scanout."""
    reasons = []
    with zipfile.ZipFile(path) as archive, native_log(archive) as log:
        run = json.loads(archive.read('public-probe.json'))
        settings, target_reasons = exact_qhd_settings(run, log.read().decode('utf-8'))
        reasons.extend(target_reasons)
        if settings != (timing_run.get('settings') or {}).get('qhd'):
            reasons.append('capture route or native presentation settings differ from timing')
        if run.get('runner_sha256') != timing_run.get('exe_sha256'):
            reasons.append('capture and timing used different executables')
        if run.get('frame_timing'):
            reasons.append('capture must be separate from timing')
        def inside(frame):
            return type(frame) is int and any(first <= frame <= last for first, last in bounds)
        presentation = run.get('presentation_settings', {})
        if motion:
            value = run.get('motion_witness') or {}
            frames = [value.get('left'), value.get('right')]
            hashes = value.get('rgb_sha256') or {}
            if (not all(inside(frame) for frame in frames) or not frames[0] < frames[1] or
                    value.get('presented') is not True or value.get('format') != 'at1-motion-witness-v1' or
                    value.get('stage') != 'native-scene-before-window-hud' or
                    [value.get('width'), value.get('height')] != [2560, 1440] or
                    set(hashes) != {'motion-left.ppm', 'motion-middle.ppm', 'motion-right.ppm'} or
                    not all(re.fullmatch(r'[0-9a-f]{64}', h) for h in hashes.values()) or len(set(hashes.values())) != 3 or
                    run.get('interpolation_hz', {}).get('planned') != 240 or
                    presentation.get('requested_motion_hz') != 240):
                reasons.append('successful distinct QHD 240 Hz motion witness inside the timing route required')
        else:
            frames = []
            for item in run.get('presented_frames') or []:
                frame, name = item.get('source_frame'), item.get('file')
                if (not inside(frame) or item.get('size') != [2560, 1440] or
                        item.get('source_size') != [2560, 1440] or name != f'present_{frame:05d}.png' or
                        archive.namelist().count(name) != 1):
                    reasons.append('matched native QHD drawable required')
                    continue
                frames.append(frame)
            if (not frames or len(set(frames)) != len(frames) or
                    run.get('interpolation_hz', {}).get('planned') != 0 or
                    presentation.get('requested_motion_hz') != 0):
                reasons.append('separate original-frame QHD capture required')
    return {'status': 'incomplete' if reasons else 'complete', 'reasons': reasons,
            'frames': frames, 'exe_sha256': run.get('runner_sha256')}


def stock_source_budget(report: dict, runs: dict) -> dict:
    reasons = []
    if any(run['status'] != 'complete' for run in runs.values()):
        reasons.append('stock run settings are incomplete')
    if runs['before']['settings'] != runs['after']['settings']:
        reasons.append('baseline and candidate run settings differ')
    if report['intervals'] < STOCK_MIN_INTERVALS:
        reasons.append(f'at least {STOCK_MIN_INTERVALS} source intervals required')
    source = app_budget(report, p99_limit_ms=STOCK_P99_MS, require_complete_trace=True)
    if reasons or source['status'] == 'incomplete':
        status = 'incomplete'
    elif source['status'] != 'passed' or report['source_hz'] < STOCK_SOURCE_HZ:
        status = 'over_budget'
    else:
        status = 'passed'
    return {'scope': 'original source application presents only; visual fidelity and scanout need separate validation',
            'status': status, 'reasons': reasons, 'min_source_hz': STOCK_SOURCE_HZ,
            'max_p99_ms': STOCK_P99_MS, 'min_intervals': STOCK_MIN_INTERVALS}


def main() -> int:
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--before', type=Path, required=True)
    p.add_argument('--after', type=Path, required=True)
    p.add_argument('--output', type=Path, required=True)
    p.add_argument('--pipeline-gpu', type=Path, nargs=2, metavar=('BEFORE_GPU', 'AFTER_GPU'),
                   help='compare two separate GPU-timestamp archives against --before/--after CPU probe runs')
    p.add_argument('--range', action='append', dest='ranges', default=[])
    p.add_argument('--source-acks', action='store_true',
                   help='compare novel application source gaps from instrumented before/after probe archives')
    p.add_argument('--motion-presents', action='store_true',
                   help='join successful motion presents to source ACKs in explicit ranges; reconcile complete journals')
    p.add_argument('--require-motion-budget', type=float, nargs=2, metavar=('MIN_HZ', 'P99_MS'),
                   help='require complete, distinct application presents and P99 at or below P99_MS in each range')
    p.add_argument('--require-source-budget', action='store_true',
                   help='exit 1 if the candidate misses the application budget in any explicit range')
    p.add_argument('--require-source-p99', type=float, metavar='MS',
                   help='require complete source ACKs and P99 at or below MS in each explicit range')
    p.add_argument('--require-stock-60', action='store_true',
                   help='require matching stock PLAYER probes, >=60 original sources/s, P99 <=16.75 ms and >=1000 intervals')
    p.add_argument('--require-rx6800xt-qhd', action='store_true',
                   help='stock-60 plus exact native QHD/RX 6800 XT, matched isolated route and same-EXE captures')
    p.add_argument('--visual-probes', type=Path, nargs=2, metavar=('BEFORE', 'AFTER'),
                   help='separate original-frame probe archives for the exact QHD gate')
    p.add_argument('--motion-probes', type=Path, nargs=2, metavar=('BEFORE', 'AFTER'),
                   help='separate 240 Hz motion-witness probe archives for the exact QHD gate')
    p.add_argument('--strict-20ms', action='store_true',
                   help='reject any source ACK interval above 20 ms, even if p99 passes')
    route_limit = p.add_mutually_exclusive_group()
    route_limit.add_argument('--strict-18ms', action='store_const', const=18, dest='route_ms',
                             help='require a complete source journal with every interval below 18 ms')
    route_limit.add_argument('--strict-route-ms', type=int, dest='route_ms', metavar='MS',
                             help='require every source interval strictly below this many milliseconds; no missing sources')
    p.add_argument('--route-phases', action='store_true',
                   help='attach recorded CPU phase overlap to the worst strict source ACK gaps')
    p.add_argument('--route-range', action='append', metavar='FIRST:LAST',
                   help='inclusive expected source tokens for a strict route (not inferred from observed ACKs)')
    a = p.parse_args()
    route_bounds = None
    if a.require_rx6800xt_qhd:
        if not a.visual_probes or not a.motion_probes:
            p.error('exact QHD gate requires --visual-probes and --motion-probes')
        a.require_stock_60 = True
    elif a.visual_probes or a.motion_probes:
        p.error('capture probes require --require-rx6800xt-qhd')
    if a.require_stock_60:
        if a.require_source_p99 is not None or a.motion_presents or a.require_motion_budget is not None:
            p.error('--require-stock-60 does not combine with a different source or motion budget')
        a.require_source_p99 = STOCK_P99_MS
    require_source_p99 = a.require_source_p99 is not None
    source_budget_gate = a.require_source_budget or require_source_p99 or a.strict_20ms
    if require_source_p99 and (not math.isfinite(a.require_source_p99) or a.require_source_p99 <= 0):
        p.error('--require-source-p99 needs a finite positive value')
    if a.route_ms is not None:
        if a.route_ms <= 0:
            p.error('--strict-route-ms needs a positive integer')
        if not a.source_acks or len(a.route_range or ()) != 1:
            p.error('strict route needs --source-acks and exactly one --route-range FIRST:LAST')
        if a.ranges or source_budget_gate:
            p.error('strict route does not combine with --range or a per-range source budget')
        if not re.fullmatch(r'[0-9]+:[0-9]+', a.route_range[0]):
            p.error('--route-range must be FIRST:LAST with positive frame IDs')
        route_first, route_last = map(int, a.route_range[0].split(':'))
        if not 1 <= route_first < route_last:
            p.error('--route-range must be FIRST:LAST with 1 <= FIRST < LAST')
        route_bounds = route_first, route_last
    elif a.route_range:
        p.error('--route-range requires --strict-18ms or --strict-route-ms')
    if a.route_phases and route_bounds is None:
        p.error('--route-phases requires a strict source route')
    if source_budget_gate and not (a.source_acks and a.ranges):
        p.error('source budget checks need --source-acks and at least one explicit --range')
    if a.motion_presents and not (a.source_acks and a.ranges):
        p.error('--motion-presents needs --source-acks and at least one explicit --range')
    if a.require_motion_budget is not None:
        if not a.motion_presents or route_bounds is not None:
            p.error('--require-motion-budget needs --motion-presents on explicit frame ranges')
        if any(not math.isfinite(value) or value <= 0 for value in a.require_motion_budget):
            p.error('--require-motion-budget limits must be finite positive numbers')
    before, after = load(a.before), load(a.after)
    paths = {'before': a.before, 'after': a.after}
    acks = {}
    source_traces = {}
    traces = {}
    if route_bounds is not None:
        first, last = route_bounds
        # A candidate may run extra EE ticks after LAST so its final queued
        # source can present before shutdown. Both captures must span the route.
        for label, rows in [('before', before), ('after', after)]:
            if first not in rows or last not in rows:
                p.error(f'--route-range endpoints not in {label} capture: {first}:{last}')
        ranges = [f'{first}:{last}']
    else:
        if before.keys() != after.keys():
            raise ValueError('before/after frame identities differ')
        if a.source_acks:
            if a.motion_presents or require_source_p99:
                source_traces = {label: load_source_ack_trace(path) for label, path in paths.items()}
                acks = {label: source[0] for label, source in source_traces.items()}
            else:
                acks = {label: load_source_acks(path) for label, path in paths.items()}
            if a.motion_presents:
                traces = {label: (source_traces[label], load_motion_presents(path)) for label, path in paths.items()}
        ranges = a.ranges or [f'{next(iter(before))}:{next(reversed(before))}']
    result = {'percentiles': 'nearest rank',
              'scope': 'logged refresh intervals only; process CPU is not GPU time; workload counts retained',
              'sources': {label: {'path': str(path), 'sha256': hashlib.file_digest(path.open('rb'), 'sha256').hexdigest()}
                          for label, path in paths.items()},
              'ranges': {}}
    if a.pipeline_gpu:
        result['pipeline'] = compare_pipeline(paths, dict(zip(paths, a.pipeline_gpu, strict=True)))
    stock_runs = {label: stock_run_settings(path, a.require_rx6800xt_qhd)
                  for label, path in paths.items()} if a.require_stock_60 else {}
    if stock_runs:
        result['stock_runs'] = stock_runs
    for name in ranges:
        first, last = map(int, name.split(':'))
        if not 1 <= first <= last or first not in before or last not in before:
            raise ValueError('range endpoints not in capture: '+name)
        b, c = summarize(before, first, last), summarize(after, first, last)
        # Equal totals can conceal a missed draw followed by a double draw.
        shape_mismatches = sum(before[i]['shapes'] != after[i]['shapes']
                               for i in range(first, last + 1))
        result['ranges'][name] = {'before': b, 'after': c,
                                 'same_shapes': shape_mismatches == 0,
                                 'frames_with_different_shape_counts': shape_mismatches}
        if acks:
            reports = {label: summarize_source_acks(events, first, last) for label, events in acks.items()}
            if require_source_p99:
                for label, (_, overflow, journal) in source_traces.items():
                    reports[label].update(trace_journal=journal, trace_overflow=overflow)
            result['ranges'][name]['source_acks'] = reports
            limit = 20 if a.strict_20ms else None
            result['ranges'][name]['app_budget'] = {
                label: app_budget(report, max_gap_ms=limit,
                                  p99_limit_ms=a.require_source_p99 if require_source_p99 else 20,
                                  require_complete_trace=require_source_p99)
                for label, report in reports.items()
            }
            if stock_runs:
                result['ranges'][name]['stock_budget'] = stock_source_budget(reports['after'], stock_runs)
        if traces:
            result['ranges'][name]['motion_presents'] = {
                label: summarize_motion_presents(source, motion, first, last)
                for label, (source, motion) in traces.items()
            }
        if a.require_motion_budget is not None:
            window = result['ranges'][name]
            window['motion_budget'] = motion_budget(
                window['motion_presents']['after'], last - first + 1, *a.require_motion_budget)
    if route_bounds is not None:
        route_first, route_last = route_bounds
        assert a.route_ms is not None
        route = {
            'scope': 'application source acknowledgements across the declared route; not physical scanout',
            'first_expected': route_first, 'last_expected': route_last,
            'expected_sources': route_last - route_first + 1,
            'exclusive_limit_ns': a.route_ms * NS_PER_MS,
        }
        for label, path in paths.items():
            events, overflow, journal = load_source_ack_trace(path)
            route[label] = strict_route_budget(events, route_first, route_last, overflow=overflow, journal=journal,
                                               limit_ns=route['exclusive_limit_ns'])
            if a.route_phases:
                attach_route_phases(route[label],events,path)
        result['source_ack_route'] = route
    if a.require_rx6800xt_qhd:
        bounds = [tuple(map(int, name.split(':'))) for name in ranges]
        captures = {kind: {label: qhd_capture_evidence(path, stock_runs[label], bounds, motion=kind == 'motion')
                           for label, path in zip(paths, probes, strict=True)}
                    for kind, probes in [('visual', a.visual_probes), ('motion', a.motion_probes)]}
        matched = sorted(captures['visual']['before']['frames']) == sorted(captures['visual']['after']['frames'])
        result['qhd_capture_evidence'] = {
            'status': 'complete' if matched and all(value['status'] == 'complete'
                        for group in captures.values() for value in group.values()) else 'incomplete',
            'matched_original_frames': matched, 'captures': captures,
            'scope': 'RX 6800 XT/QHD/same executable evidence; not a visual correctness or physical scanout verdict',
        }
    a.output.parent.mkdir(parents=True, exist_ok=True)
    a.output.write_text(json.dumps(result, ensure_ascii=False, indent=2)+'\n', encoding='utf-8')
    print(json.dumps(result, ensure_ascii=False, indent=2))
    if route_bounds is not None:
        return int(result['source_ack_route']['after']['status'] != 'passed')
    if stock_runs and any(window['stock_budget']['status'] != 'passed' for window in result['ranges'].values()):
        return 1
    if a.require_rx6800xt_qhd and result['qhd_capture_evidence']['status'] != 'complete':
        return 1
    if a.require_motion_budget is not None and any(window['motion_budget']['status'] != 'passed'
                                                  for window in result['ranges'].values()):
        return 1
    if source_budget_gate and any(window['app_budget']['after']['status'] != 'passed'
                                  for window in result['ranges'].values()):
        return 1
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
, text, re.M))
    if rasters != {(100, 2560, 1440, 2560, 1440)} or '[video-live]' in text:
        reasons.append('unchanged native 2560x1440 at exactly 100 percent required')
    route = run.get('route') or {}
    if (not route.get('boot_manifest_sha256') or not route.get('inputs') or
            (route.get('viewport') or [])[:4] != [2560, 1440, 100, '1'] or
            not run.get('qa_card_seed_sha256')):
        reasons.append('explicit matched input route and isolated card required')
    if (not re.fullmatch(r'[0-9a-f]{64}', run.get('runner_sha256') or '') or
            run.get('runner_sha256') != run.get('launcher_sha256') or
            not run.get('requested_frames') or run['requested_frames'] != run.get('observed_frames') or
            run.get('exit_code') != 0 or run.get('evidence_error') or run.get('native_failure_lines') or
            run.get('renderer') != 'native' or run.get('speed_limiter') != 'enabled' or
            '[pace] PS2_NO_LIMIT is set:' in text or run.get('hd_disabled') is not True or run.get('resource_pack')):
        reasons.append('successful paced native probe with original art and executable digest required')
    settings = {'adapter': adapter, 'route': route, 'frames': run.get('observed_frames'),
                'card': run.get('qa_card_seed_sha256'), 'language': run.get('language'),
                'backend': run.get('gpu_backend', {}).get('actual'),
                'present_mode': run.get('surface_presentation', {}).get('actual_mode'),
                'latency_hint': run.get('surface_presentation', {}).get('actual_latency_hint')}
    if not settings['backend'] or not settings['present_mode'] or not settings['language']:
        reasons.append('actual backend, presentation mode and language required')
    return settings, reasons


def stock_run_settings(path: Path, require_qhd: bool = False) -> dict:
    """Use the existing PLAYER probe receipt, not a filename claiming 'stock'."""
    reasons = []
    with zipfile.ZipFile(path) as archive:
        receipts = [name for name in archive.namelist() if Path(name).name == 'public-probe.json']
        if len(receipts) != 1:
            return {'status': 'incomplete', 'reasons': ['one public-probe.json required'], 'settings': None}
        run = json.loads(archive.read(receipts[0]))
        with native_log(archive) as log:
            text = log.read().decode('utf-8')
    presentation = run.get('presentation_settings', {})
    if (presentation.get('requested_cap') != 60 or presentation.get('requested_motion_hz') != 0 or
            presentation.get('motion_grid_hz') != 0 or run.get('interpolation_hz', {}).get('planned') != 0):
        reasons.append('60 Hz cap and disabled interpolation must be observed')
    if run.get('speed_limiter') != 'enabled' or '[pace] PS2_NO_LIMIT is set:' in text:
        reasons.append('normal simulation pacing required')
    if run.get('audio_output', {}).get('requested') != 'normal':
        reasons.append('normal audio required')
    if run.get('hd_disabled') is not True or run.get('resource_pack') is not None:
        reasons.append('original resources must be selected with --no-hd')
    if run.get('renderer') != 'native' or run.get('exit_code') != 0 or run.get('evidence_error') or run.get('native_failure_lines'):
        reasons.append('a successful native PLAYER probe required')
    if any(run.get(key) for key in ('capture', 'presented_frames', 'motion_witness', 'scene_audit')):
        reasons.append('timing must be recorded separately from visual readback and scene audit')
    rasters = sorted(set(tuple(map(int, match)) for match in re.findall(
        r'^\[video\] native PC scene: render (\d+)%, fitted (\d+)x(\d+), raster target (\d+)x(\d+)\r?$', text, re.M)))
    if not rasters or any(row[0] < 100 for row in rasters) or '[video-live]' in text:
        reasons.append('unchanged native raster at 100 percent or higher required')
    settings = {
        'raster': rasters, 'language': run.get('language'),
        'gpu_backend': run.get('gpu_backend', {}).get('actual'),
        'present_mode': run.get('surface_presentation', {}).get('actual_mode'),
        'latency_hint': run.get('surface_presentation', {}).get('actual_latency_hint'),
        'audio_driver': run.get('audio_output', {}).get('driver'),
        'card_seed_sha256': run.get('qa_card_seed_sha256'),
    }
    if not settings['gpu_backend'] or not settings['present_mode'] or not settings['audio_driver']:
        reasons.append('actual GPU, presentation and audio settings required')
    if require_qhd:
        settings['qhd'], target_reasons = exact_qhd_settings(run, text)
        reasons.extend(target_reasons)
    return {'status': 'incomplete' if reasons else 'complete', 'reasons': reasons, 'settings': settings,
            'exe_sha256': run.get('runner_sha256')}


def stock_source_budget(report: dict, runs: dict) -> dict:
    reasons = []
    if any(run['status'] != 'complete' for run in runs.values()):
        reasons.append('stock run settings are incomplete')
    if runs['before']['settings'] != runs['after']['settings']:
        reasons.append('baseline and candidate run settings differ')
    if report['intervals'] < STOCK_MIN_INTERVALS:
        reasons.append(f'at least {STOCK_MIN_INTERVALS} source intervals required')
    source = app_budget(report, p99_limit_ms=STOCK_P99_MS, require_complete_trace=True)
    if reasons or source['status'] == 'incomplete':
        status = 'incomplete'
    elif source['status'] != 'passed' or report['source_hz'] < STOCK_SOURCE_HZ:
        status = 'over_budget'
    else:
        status = 'passed'
    return {'scope': 'original source application presents only; visual fidelity and scanout need separate validation',
            'status': status, 'reasons': reasons, 'min_source_hz': STOCK_SOURCE_HZ,
            'max_p99_ms': STOCK_P99_MS, 'min_intervals': STOCK_MIN_INTERVALS}


def main() -> int:
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--before', type=Path, required=True)
    p.add_argument('--after', type=Path, required=True)
    p.add_argument('--output', type=Path, required=True)
    p.add_argument('--pipeline-gpu', type=Path, nargs=2, metavar=('BEFORE_GPU', 'AFTER_GPU'),
                   help='compare two separate GPU-timestamp archives against --before/--after CPU probe runs')
    p.add_argument('--range', action='append', dest='ranges', default=[])
    p.add_argument('--source-acks', action='store_true',
                   help='compare novel application source gaps from instrumented before/after probe archives')
    p.add_argument('--motion-presents', action='store_true',
                   help='join successful motion presents to source ACKs in explicit ranges; reconcile complete journals')
    p.add_argument('--require-motion-budget', type=float, nargs=2, metavar=('MIN_HZ', 'P99_MS'),
                   help='require complete, distinct application presents and P99 at or below P99_MS in each range')
    p.add_argument('--require-source-budget', action='store_true',
                   help='exit 1 if the candidate misses the application budget in any explicit range')
    p.add_argument('--require-source-p99', type=float, metavar='MS',
                   help='require complete source ACKs and P99 at or below MS in each explicit range')
    p.add_argument('--require-stock-60', action='store_true',
                   help='require matching stock PLAYER probes, >=60 original sources/s, P99 <=16.75 ms and >=1000 intervals')
    p.add_argument('--strict-20ms', action='store_true',
                   help='reject any source ACK interval above 20 ms, even if p99 passes')
    route_limit = p.add_mutually_exclusive_group()
    route_limit.add_argument('--strict-18ms', action='store_const', const=18, dest='route_ms',
                             help='require a complete source journal with every interval below 18 ms')
    route_limit.add_argument('--strict-route-ms', type=int, dest='route_ms', metavar='MS',
                             help='require every source interval strictly below this many milliseconds; no missing sources')
    p.add_argument('--route-phases', action='store_true',
                   help='attach recorded CPU phase overlap to the worst strict source ACK gaps')
    p.add_argument('--route-range', action='append', metavar='FIRST:LAST',
                   help='inclusive expected source tokens for a strict route (not inferred from observed ACKs)')
    a = p.parse_args()
    route_bounds = None
    if a.require_stock_60:
        if a.require_source_p99 is not None or a.motion_presents or a.require_motion_budget is not None:
            p.error('--require-stock-60 does not combine with a different source or motion budget')
        a.require_source_p99 = STOCK_P99_MS
    require_source_p99 = a.require_source_p99 is not None
    source_budget_gate = a.require_source_budget or require_source_p99 or a.strict_20ms
    if require_source_p99 and (not math.isfinite(a.require_source_p99) or a.require_source_p99 <= 0):
        p.error('--require-source-p99 needs a finite positive value')
    if a.route_ms is not None:
        if a.route_ms <= 0:
            p.error('--strict-route-ms needs a positive integer')
        if not a.source_acks or len(a.route_range or ()) != 1:
            p.error('strict route needs --source-acks and exactly one --route-range FIRST:LAST')
        if a.ranges or source_budget_gate:
            p.error('strict route does not combine with --range or a per-range source budget')
        if not re.fullmatch(r'[0-9]+:[0-9]+', a.route_range[0]):
            p.error('--route-range must be FIRST:LAST with positive frame IDs')
        route_first, route_last = map(int, a.route_range[0].split(':'))
        if not 1 <= route_first < route_last:
            p.error('--route-range must be FIRST:LAST with 1 <= FIRST < LAST')
        route_bounds = route_first, route_last
    elif a.route_range:
        p.error('--route-range requires --strict-18ms or --strict-route-ms')
    if a.route_phases and route_bounds is None:
        p.error('--route-phases requires a strict source route')
    if source_budget_gate and not (a.source_acks and a.ranges):
        p.error('source budget checks need --source-acks and at least one explicit --range')
    if a.motion_presents and not (a.source_acks and a.ranges):
        p.error('--motion-presents needs --source-acks and at least one explicit --range')
    if a.require_motion_budget is not None:
        if not a.motion_presents or route_bounds is not None:
            p.error('--require-motion-budget needs --motion-presents on explicit frame ranges')
        if any(not math.isfinite(value) or value <= 0 for value in a.require_motion_budget):
            p.error('--require-motion-budget limits must be finite positive numbers')
    before, after = load(a.before), load(a.after)
    paths = {'before': a.before, 'after': a.after}
    acks = {}
    source_traces = {}
    traces = {}
    if route_bounds is not None:
        first, last = route_bounds
        # A candidate may run extra EE ticks after LAST so its final queued
        # source can present before shutdown. Both captures must span the route.
        for label, rows in [('before', before), ('after', after)]:
            if first not in rows or last not in rows:
                p.error(f'--route-range endpoints not in {label} capture: {first}:{last}')
        ranges = [f'{first}:{last}']
    else:
        if before.keys() != after.keys():
            raise ValueError('before/after frame identities differ')
        if a.source_acks:
            if a.motion_presents or require_source_p99:
                source_traces = {label: load_source_ack_trace(path) for label, path in paths.items()}
                acks = {label: source[0] for label, source in source_traces.items()}
            else:
                acks = {label: load_source_acks(path) for label, path in paths.items()}
            if a.motion_presents:
                traces = {label: (source_traces[label], load_motion_presents(path)) for label, path in paths.items()}
        ranges = a.ranges or [f'{next(iter(before))}:{next(reversed(before))}']
    result = {'percentiles': 'nearest rank',
              'scope': 'logged refresh intervals only; process CPU is not GPU time; workload counts retained',
              'sources': {label: {'path': str(path), 'sha256': hashlib.file_digest(path.open('rb'), 'sha256').hexdigest()}
                          for label, path in paths.items()},
              'ranges': {}}
    if a.pipeline_gpu:
        result['pipeline'] = compare_pipeline(paths, dict(zip(paths, a.pipeline_gpu, strict=True)))
    stock_runs = {label: stock_run_settings(path) for label, path in paths.items()} if a.require_stock_60 else {}
    if stock_runs:
        result['stock_runs'] = stock_runs
    for name in ranges:
        first, last = map(int, name.split(':'))
        if not 1 <= first <= last or first not in before or last not in before:
            raise ValueError('range endpoints not in capture: '+name)
        b, c = summarize(before, first, last), summarize(after, first, last)
        # Equal totals can conceal a missed draw followed by a double draw.
        shape_mismatches = sum(before[i]['shapes'] != after[i]['shapes']
                               for i in range(first, last + 1))
        result['ranges'][name] = {'before': b, 'after': c,
                                 'same_shapes': shape_mismatches == 0,
                                 'frames_with_different_shape_counts': shape_mismatches}
        if acks:
            reports = {label: summarize_source_acks(events, first, last) for label, events in acks.items()}
            if require_source_p99:
                for label, (_, overflow, journal) in source_traces.items():
                    reports[label].update(trace_journal=journal, trace_overflow=overflow)
            result['ranges'][name]['source_acks'] = reports
            limit = 20 if a.strict_20ms else None
            result['ranges'][name]['app_budget'] = {
                label: app_budget(report, max_gap_ms=limit,
                                  p99_limit_ms=a.require_source_p99 if require_source_p99 else 20,
                                  require_complete_trace=require_source_p99)
                for label, report in reports.items()
            }
            if stock_runs:
                result['ranges'][name]['stock_budget'] = stock_source_budget(reports['after'], stock_runs)
        if traces:
            result['ranges'][name]['motion_presents'] = {
                label: summarize_motion_presents(source, motion, first, last)
                for label, (source, motion) in traces.items()
            }
        if a.require_motion_budget is not None:
            window = result['ranges'][name]
            window['motion_budget'] = motion_budget(
                window['motion_presents']['after'], last - first + 1, *a.require_motion_budget)
    if route_bounds is not None:
        route_first, route_last = route_bounds
        assert a.route_ms is not None
        route = {
            'scope': 'application source acknowledgements across the declared route; not physical scanout',
            'first_expected': route_first, 'last_expected': route_last,
            'expected_sources': route_last - route_first + 1,
            'exclusive_limit_ns': a.route_ms * NS_PER_MS,
        }
        for label, path in paths.items():
            events, overflow, journal = load_source_ack_trace(path)
            route[label] = strict_route_budget(events, route_first, route_last, overflow=overflow, journal=journal,
                                               limit_ns=route['exclusive_limit_ns'])
            if a.route_phases:
                attach_route_phases(route[label],events,path)
        result['source_ack_route'] = route
    a.output.parent.mkdir(parents=True, exist_ok=True)
    a.output.write_text(json.dumps(result, ensure_ascii=False, indent=2)+'\n', encoding='utf-8')
    print(json.dumps(result, ensure_ascii=False, indent=2))
    if route_bounds is not None:
        return int(result['source_ack_route']['after']['status'] != 'passed')
    if stock_runs and any(window['stock_budget']['status'] != 'passed' for window in result['ranges'].values()):
        return 1
    if a.require_motion_budget is not None and any(window['motion_budget']['status'] != 'passed'
                                                  for window in result['ranges'].values()):
        return 1
    if source_budget_gate and any(window['app_budget']['after']['status'] != 'passed'
                                  for window in result['ranges'].values()):
        return 1
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
