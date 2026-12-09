#!/usr/bin/env python3
"""Attribute llvmpipe's measured LLVM calls to interval unions in one Vulkan submission."""
import argparse
from collections import Counter, defaultdict
import csv
import json
from pathlib import Path
import re
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from gpu_pass_timing import read_passes


def union(spans):
    result = []
    for begin, end in sorted(spans):
        if end < begin:
            raise ValueError('clock wrap or negative interval')
        if result and begin <= result[-1][1]:
            result[-1] = (result[-1][0], max(end, result[-1][1]))
        else:
            result.append((begin, end))
    return result


def length(spans):
    return sum(end - begin for begin, end in spans)


def residual(begin, end, children):
    cursor = begin
    for a, b in union(children):
        if cursor < min(end, a):
            yield cursor, min(end, a)
        cursor = max(cursor, b)
    if cursor < end:
        yield cursor, end


def group_spans(lists):
    groups = defaultdict(list)
    for row in lists:
        children = defaultdict(list)
        for s in row['scopes']:
            if s['kind'] == 'render_pass':
                continue
            label = (s['phase'], s['kind'], s['label'], s['pipeline'])
            if s['kind'] == 'graphics':
                children[s['pass_id']].append(s)
            if s['begin_tick'] is not None:
                groups[label].append((s['begin_tick'], s['end_tick']))
        for s in row['scopes']:
            if s['kind'] != 'render_pass' or s['begin_tick'] is None:
                continue
            enclosed = children[s['pass_id']]
            measured = [(c['begin_tick'], c['end_tick']) for c in enclosed if c['begin_tick'] is not None]
            owners = {(c['label'], c['pipeline']) for c in enclosed}
            stage = None
            if len(owners) == 1 and len(measured) == len(enclosed) and not row['dropped']:
                stage = owners.pop()
            label = (s['phase'], 'pass residual', s['label'] + ' / ' + (stage[0] if stage else 'unresolved'),
                     stage[1] if stage else None)
            groups[label].extend(residual(s['begin_tick'], s['end_tick'], measured))
    return groups


def llvm_intersection(spans, calls):
    clipped = []
    active = Counter()
    partial = 0
    for begin, end, cpu, operation, name in calls:
        overlaps = [(max(begin, a), min(end, b)) for a, b in spans if a < end and begin < b]
        if not overlaps:
            continue
        clipped.extend(overlaps)
        if length(overlaps) == end - begin:
            active[(operation, name)] += cpu
        else:
            partial += 1
    return dict(llvm_wall_overlap_ns=length(union(clipped)), partial_llvm_calls=partial,
                fully_contained_llvm_cpu_ns=[dict(operation=op, value=name, cpu_ns=ns)
                                            for (op, name), ns in active.most_common()])


def read_calls(path):
    with path.open() as f:
        header = re.fullmatch(r'count=(\d+) limit=(\d+)\n', next(f, ''))
        if not header or int(header[1]) > int(header[2]):
            raise ValueError('incomplete LLVM journal')
        rows = csv.DictReader(f, delimiter='\t')
        calls = []
        threads = defaultdict(list)
        for r in rows:
            b, e, cpu = (int(r[k]) for k in ('begin_ns', 'end_ns', 'cpu_ns'))
            threads[int(r['tid'])].append((b, e))
            calls.append((b, e, cpu, r['operation'], r['value']))
    if len(calls) != int(header[1]) or any(b <= 0 or e < b or cpu < 0 for b, e, cpu, *_ in calls):
        raise ValueError('incomplete LLVM interval')
    for entries in threads.values():
        if length(entries) != length(union(entries)):
            raise ValueError('overlapping LLVM calls on the same thread require separate CPU attribution')
    return calls


def validate_clock(path):
    lines = path.read_text().splitlines()
    if not lines or not re.fullmatch(r'name=llvmpipe.* period=1\.0+', lines[0]):
        raise ValueError('expected calibrated llvmpipe clock at 1 ns/tick')
    pairs = [re.fullmatch(r'gpu=(\d+) monotonic=(\d+) delta_ns=0 max_deviation_ns=(\d+)', row)
             for row in lines[1:]]
    if len(pairs) < 2 or any(pair is None or pair[1] != pair[2] or int(pair[3]) > 1 for pair in pairs):
        raise ValueError('device ticks did not calibrate to CLOCK_MONOTONIC')
    return lines[0]


def main():
    p = argparse.ArgumentParser(description=__doc__)
    for arg in ('native_log', 'llvm_tsv', 'clock_before', 'clock_after'):
        p.add_argument(arg, type=Path)
    p.add_argument('submission', type=int, nargs='+')
    args = p.parse_args()
    if validate_clock(args.clock_before) != validate_clock(args.clock_after):
        raise ValueError('calibrations used different devices')
    with args.native_log.open() as f:
        header, submissions = read_passes(f)
    if header['period_ns'] != 1 or header['valid_bits'] != 64:
        raise ValueError('Vulkan journal clock differs from calibrated llvmpipe clock')
    calls = read_calls(args.llvm_tsv)
    out = {}
    for index in args.submission:
        if index not in submissions:
            raise ValueError(f'submission {index} absent')
        groups = group_spans(submissions[index])
        ranges = union(span for sequence in groups.values() for span in sequence)
        rows = []
        for (phase, kind, label, pipeline), sequence in groups.items():
            spans = union(sequence)
            rows.append(dict(phase=phase, kind=kind, label=label, pipeline=pipeline,
                             covered_ns=length(spans), **llvm_intersection(spans, calls)))
        out[index] = dict(union_ns=length(ranges), **llvm_intersection(ranges, calls),
                          groups=sorted(rows, key=lambda r: r['covered_ns'], reverse=True))
    print(json.dumps(dict(capture=header, submissions=out), indent=2))


if __name__ == '__main__':
    main()
