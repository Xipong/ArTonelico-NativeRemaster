#!/usr/bin/env python3
"""Offline bounded readback-profile observer. Wall timers overlap, not CPU/GPU time.

Read a native log or exact ZIP member. Never launches/attaches/writes game state.
"""
from __future__ import annotations
import argparse
import hashlib
import json
from pathlib import Path
import re
import zipfile

MARKER = '[readback-profile] '
OWNERS = ('ee', 'render', 'post')
U64 = (1 << 64) - 1
ROW = re.compile(r'frame=([0-9]+) owner=(ee|render|post) values=n/sum/min/max(?: (.*))?\Z')
TERM = re.compile(r'terminal owner=(ee|render|post) reason=(interval_complete|fifo_interval_complete|session_stop_snapshot) interval=([0-9]+):([0-9]+) wall_ns_overlap_not_cpu_or_gpu=1 map_ready=render_observation_upper_bound\Z')
METRIC = re.compile(r'([a-z][a-z0-9_]*)=([0-9]+)/([0-9]+)/([0-9]+)/([0-9]+)\Z')


def inspect(text: str) -> dict:
    rows = {}
    terminals = {}
    errors = []
    selected = 0
    for line_number, line in enumerate(text.splitlines(), 1):
        if MARKER not in line:
            continue
        selected += 1
        if line.count(MARKER) != 1:
            errors.append({'line': line_number, 'error': 'multiple profile records on one line'})
            continue
        value = line.split(MARKER, 1)[1]
        terminal = TERM.fullmatch(value)
        if terminal:
            owner, reason, first, last = terminal.groups()
            first, last = int(first), int(last)
            if owner in terminals:
                errors.append({'line': line_number, 'error': 'duplicate terminal', 'owner': owner})
            elif not 0 <= first <= last <= 0xffffffff or last-first >= 64:
                errors.append({'line': line_number, 'error': 'invalid bounded interval'})
            else:
                terminals[owner] = {'reason': reason, 'interval': [first, last]}
            continue
        row = ROW.fullmatch(value)
        if not row:
            errors.append({'line': line_number, 'error': 'malformed profile record'})
            continue
        frame, owner, fields = row.groups()
        frame = int(frame)
        key = (frame, owner)
        if frame > 0xffffffff or key in rows:
            errors.append({'line': line_number, 'error': 'invalid or duplicate frame/owner', 'frame': frame, 'owner': owner})
            continue
        metrics = {}
        for field in fields.split() if fields else ():
            match = METRIC.fullmatch(field)
            if not match:
                errors.append({'line': line_number, 'error': 'malformed metric'})
                continue
            name, *numbers = match.groups()
            n, total, low, high = map(int, numbers)
            if name in metrics or any(x > U64 for x in (n, total, low, high)) or not n or low > high or not n*low <= total <= n*high:
                errors.append({'line': line_number, 'error': 'inconsistent or duplicate metric', 'metric': name})
                continue
            metrics[name] = {'n': n, 'sum': total, 'min': low, 'max': high}
        rows[key] = metrics
    intervals = {tuple(v['interval']) for v in terminals.values()}
    if len(intervals) > 1:
        errors.append({'error': 'owner intervals disagree'})
    interval = next(iter(intervals)) if len(intervals) == 1 else None
    missing = []
    if interval:
        first, last = interval
        missing = [{'frame': f, 'owner': o} for f in range(first, last+1) for o in OWNERS if (f, o) not in rows]
        for frame, owner in rows:
            if not first <= frame <= last:
                errors.append({'error': 'row outside terminal interval', 'frame': frame, 'owner': owner})
    for owner, entry in terminals.items():
        expected = 'interval_complete' if owner == 'ee' else 'fifo_interval_complete'
        if entry['reason'] not in (expected, 'session_stop_snapshot'):
            errors.append({'error': 'wrong completion boundary for owner', 'owner': owner})
    aggregate = {owner: {} for owner in OWNERS}
    for (_, owner), values in rows.items():
        for name, data in values.items():
            acc = aggregate[owner].setdefault(name, {'n': 0, 'sum': 0, 'min': data['min'], 'max': data['max']})
            acc['n'] += data['n']
            acc['sum'] += data['sum']
            acc['min'] = min(acc['min'], data['min'])
            acc['max'] = max(acc['max'], data['max'])
    for values in aggregate.values():
        for name, data in values.items():
            if name.endswith('_ns'):
                data.update(sum_ms=data['sum']/1e6, min_ms=data['min']/1e6, max_ms=data['max']/1e6)
    complete = interval is not None and not missing and set(terminals) == set(OWNERS) and all(v['reason'] != 'session_stop_snapshot' for v in terminals.values())
    status = 'invalid' if errors else 'absent' if not selected else 'complete' if complete else 'partial'
    return {'status': status, 'scope': 'diagnostic overlapping wall intervals; never sum roles/nested timers as CPU/GPU work',
            'map_ready': 'first render observation upper bound, not callback/GPU timestamp',
            'interval': list(interval) if interval else None, 'row_count': len(rows),
            'terminals': terminals, 'missing_rows': missing, 'errors': errors, 'aggregate': aggregate}


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    source = parser.add_mutually_exclusive_group(required=True)
    source.add_argument('--input', type=Path)
    source.add_argument('--archive', type=Path)
    parser.add_argument('--member', default='native.log')
    parser.add_argument('--output', type=Path)
    args = parser.parse_args()
    if args.archive:
        with zipfile.ZipFile(args.archive) as z:
            if z.namelist().count(args.member) != 1:
                parser.error('exactly one requested ZIP member required')
            raw = z.read(args.member)
        identity = str(args.archive.resolve()) + '!' + args.member
    else:
        raw = args.input.read_bytes()
        identity = str(args.input.resolve())
    # Other guest stderr may use a legacy codepage; profiler records are ASCII.
    # Replacement inside a selected record still fails the strict grammar.
    result = inspect(raw.decode('utf-8', errors='replace'))
    result['input'] = {'identity': identity, 'sha256': hashlib.sha256(raw).hexdigest()}
    encoded = json.dumps(result, ensure_ascii=False, indent=2) + '\n'
    if args.output:
        # Acceptance receipts are fresh outputs, never silently replaced.
        with args.output.open('x', encoding='utf-8') as f:
            f.write(encoded)
    else:
        print(encoded, end='')
    return 0 if result['status'] == 'complete' else 3 if result['status'] == 'partial' else 2


if __name__ == '__main__':
    raise SystemExit(main())
