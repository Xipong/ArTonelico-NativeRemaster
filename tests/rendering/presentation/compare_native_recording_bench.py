#!/usr/bin/env python3
"""Alternate warmed baseline/candidate processes and summarize native recording and submission CPU work.

Each binary validates its original and sampled RGBA/D32 outside the timer.
Report command recording, finish/submit and their combined CPU time.
The completed interval includes queue retirement. Readback and encoder creation stay outside timing.
Wall time includes scheduling and waits. Linux per-thread CPU time measures the
recording thread only, excluding preemption, blocking and driver worker threads.
"""
import argparse
import csv
import json
import math
import os
from pathlib import Path
import re
from statistics import median
import subprocess
import time

PHASES = ('record', 'finish_submit', 'total', 'record_cpu', 'finish_submit_cpu', 'total_cpu', 'completed')


def distribution(values):
    ordered = sorted(values)
    def percentile(q):
        at = (len(ordered) - 1) * q
        lo, hi = math.floor(at), math.ceil(at)
        return ordered[lo] + (ordered[hi] - ordered[lo]) * (at - lo)
    return dict(n=len(ordered), p50_ms=percentile(.5) / 1000, p95_ms=percentile(.95) / 1000,
                p99_ms=percentile(.99) / 1000, max_ms=ordered[-1] / 1000)


WORK = ('instances', 'buckets', 'passes', 'dispatches', 'draws', 'descriptor_sets',
        'descriptor_entries', 'sealed_pages', 'sealed_bytes', 'buffer_refs', 'set_refs',
        'visibility_dependencies')


def parse_run(stdout, stderr, args):
    log = stdout + '\n' + stderr
    adapters = re.findall(r'^\[gpu\] Vulkan: (.+)$', log, re.M)
    if (len(adapters) != 1 or '[gpu] graphics API: Vulkan' not in log or
            'Validation Error' in log or '[at1-vulkan-validation] ERROR:' in log):
        raise ValueError('missing or ambiguous Vulkan device, or validation error')

    def records(kind, pattern, count):
        rows = [line for line in stdout.splitlines() if line.startswith(kind + ' ')]
        matches = [re.fullmatch(kind + ' ' + pattern, line) for line in rows]
        if len(rows) != count or not all(matches):
            raise ValueError(f'expected {count} complete {kind} rows')
        return [match.groups() for match in matches]

    acceptance, = records('BENCH_ACCEPT',
        r'samples=(\d+) warmup=(\d+) original_oracles=2 sampled_oracles=6 dimensions=([1-9]\d*x[1-9]\d*) '
        r'texture_run=(\d+) homogeneous=([01]) visibility_batches=(\d+)', 1)
    expected = (args.samples, args.warmup, args.texture_run, int(args.homogeneous), args.visibility_batches)
    if tuple(map(int, (*acceptance[:2], *acceptance[3:]))) != expected:
        raise ValueError('recorded workload differs from requested workload')
    counts, = records('BENCH_COUNTS', ' '.join(key + r'=(\d+)' for key in WORK), 1)
    work = dict(zip(WORK, map(int, counts)))
    if work['instances'] != args.instances or not work['draws'] or not work['passes']:
        raise ValueError('missing World work or wrong instance count')
    planes = records('BENCH_PLANES', r'index=(\d+) rgba=([0-9a-f]{16}) d32=([0-9a-f]{16})', 8)
    if [int(row[0]) for row in planes] != list(range(8)) or [r[1:] for r in planes[2:5]] != [r[1:] for r in planes[5:]]:
        raise ValueError('missing, reordered or unstable color/depth observations')
    measured = records('BENCH_RECORD',
        r'index=(\d+) quarter=(\d+) record_us=([\d.]+) finish_submit_us=([\d.]+) '
        r'record_cpu_us=([\d.]+) finish_submit_cpu_us=([\d.]+) completed_us=([\d.]+)', args.samples)
    isolated = records('BENCH_VISIBILITY', r'index=(\d+) batches=(\d+) completed_us=([\d.]+)',
                       args.samples if args.visibility_batches else 0)
    samples = []
    for i, (index, quarter, *durations) in enumerate(measured):
        if (int(index), int(quarter)) != (i, 1 + i % 3):
            raise ValueError(f'unexpected sample index or animation phase at {i}')
        record, submit, cpu, finish, completed = map(float, durations)
        row = dict(index=i, quarter=int(quarter), record_us=record, finish_submit_us=submit,
                   total_us=record + submit, record_cpu_us=cpu, finish_submit_cpu_us=finish,
                   total_cpu_us=cpu + finish, completed_us=completed)
        if not all(math.isfinite(t) for t in row.values()) or completed + .002 < record + submit:
            raise ValueError(f'inconsistent completed time at {i}')
        if isolated:
            idx, batches, elapsed = isolated[i]
            if (int(idx), int(batches)) != (i, args.visibility_batches) or not math.isfinite(float(elapsed)):
                raise ValueError(f'unexpected visibility batch at {i}')
            row = dict(index=i, quarter=int(quarter), visibility_us=float(elapsed))
        samples.append(row)
    witness = dict(adapter=adapters[0], dimensions=acceptance[2], planes=planes[:5])
    return samples, work, witness


def paired_ratios(runs, phase, metric):
    pairs = {}
    for run in runs:
        pairs.setdefault(run['pair'], {})[run['side']] = run['statistics'][phase][metric]
    ratios = [p['candidate'] / p['baseline'] for p in pairs.values() if p['baseline'] > 0]
    if len(ratios) != len(pairs):
        raise ValueError(f'baseline below timer resolution for {phase}.{metric}')
    return dict(median=median(ratios), candidate_faster=sum(r < 1 for r in ratios), pairs=len(ratios))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--baseline', type=Path, required=True)
    parser.add_argument('--candidate', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--pairs', type=int, default=4)
    parser.add_argument('--samples', type=int, default=50)
    parser.add_argument('--warmup', type=int, default=16)
    parser.add_argument('--instances', type=int, default=1100)
    parser.add_argument('--visibility-batches', type=int, default=0,
                        help='time an isolated submission of N copies of the exact visibility workload')
    parser.add_argument('--texture-run', type=int, default=0,
                        help='alternate between two texture bindings every N instances (0 keeps one)')
    parser.add_argument('--homogeneous', action='store_true',
                        help='use equivalent non-unit-W coordinates for the entire World roster')
    parser.add_argument('--max-cpu-p95-ratio', type=float,
                        help='fail above this median of paired candidate / baseline total CPU P95 ratios')
    args = parser.parse_args()
    limit = args.max_cpu_p95_ratio
    if limit is not None and (not math.isfinite(limit) or limit <= 0 or args.visibility_batches):
        parser.error('CPU P95 ratio requires recording mode and a positive finite limit')
    if not 0 <= args.visibility_batches <= 64 or args.texture_run < 0:
        parser.error('expected visibility-batches 0..64 and a nonnegative texture-run')
    phases = ('visibility',) if args.visibility_batches else PHASES
    if not (1 <= args.pairs <= 20 and 1 <= args.samples <= 1000 and
            0 <= args.warmup <= 100 and 1 <= args.instances <= 2200):
        parser.error('expected pairs 1..20, samples 1..1000, warmup 0..100, instances 1..2200')
    output = args.output.resolve()
    if (output / 'summary.json').exists() or (output / 'recording-samples.csv').exists():
        parser.error('use a fresh output directory to avoid mixing A/B runs')
    output.mkdir(parents=True, exist_ok=True)
    binaries = {side: getattr(args, side).resolve(strict=True) for side in ('baseline', 'candidate')}
    common = {key: value for key, value in os.environ.items() if not key.startswith(('PS2_', 'AT1_'))}
    common.update(AT1_TEST_SOFTWARE_ADAPTER='1',
                  PS2_TILE_THREAD='0', LP_NUM_THREADS='4')
    rows, runs = [], []
    witness = None
    for pair in range(args.pairs):
        order = ('baseline', 'candidate') if pair % 2 == 0 else ('candidate', 'baseline')
        for side in order:
            work = output / side
            (work / 'run').mkdir(parents=True, exist_ok=True)
            env = common | dict(XDG_RUNTIME_DIR=str(work / 'run'), XDG_CACHE_HOME=str(work / 'cache'))
            command = [str(binaries[side]), str(args.samples), str(args.warmup), str(args.instances),
                       str(args.visibility_batches), str(args.texture_run)]
            if args.homogeneous:
                command.append('homogeneous')
            begin = time.monotonic()
            run = subprocess.run(command, env=env, capture_output=True, text=True,
                                 timeout=max(180, args.samples * 3))
            log = run.stdout + '\n' + run.stderr
            (output / f'{pair + 1}-{side}.log').write_text(log)
            try:
                if run.returncode:
                    raise ValueError(f'exit {run.returncode}')
                samples, counts, current = parse_run(run.stdout, run.stderr, args)
                if witness is None:
                    witness = current
                if current != witness:
                    raise ValueError('Vulkan adapter, dimensions or RGBA/D32 outputs differ')
            except ValueError as error:
                raise RuntimeError(f'{side} pair {pair + 1}: {error}\n{log[-2000:]}') from error
            for sample in samples:
                sample.update(pair=pair + 1, side=side)
            rows.extend(samples)
            result = dict(pair=pair + 1, side=side, process_seconds=time.monotonic() - begin,
                          statistics={phase: distribution([row[phase + '_us'] for row in samples])
                                      for phase in phases},
                          counts=counts)
            runs.append(result)
            print(json.dumps(result), flush=True)
    with (output / 'recording-samples.csv').open('w', newline='') as stream:
        writer = csv.DictWriter(stream, fieldnames=['pair', 'side', 'index', 'quarter',
                                                   *[phase + '_us' for phase in phases]])
        writer.writeheader(); writer.writerows(rows)
    ratios = {phase: {metric: paired_ratios(runs, phase, metric) for metric in ('p50_ms', 'p95_ms', 'p99_ms')}
              for phase in (('visibility',) if args.visibility_batches else ('total_cpu', 'completed'))}
    over_limit = limit is not None and ratios['total_cpu']['p95_ms']['median'] > limit
    summary = dict(witness=witness, paired_candidate_over_baseline=ratios,
                   max_cpu_p95_ratio=limit, exceeded_cpu_limit=over_limit, pairs=args.pairs, samples_per_process=args.samples, warmup_per_process=args.warmup,
                   instances=args.instances, homogeneous=args.homogeneous, texture_run=args.texture_run, visibility_batches=args.visibility_batches,
                   lp_num_threads=4, percentile='linear interpolation; no samples dropped',
                   scope=('submit through fence, per visibility-only batch using the recorded scene inputs'
                          if args.visibility_batches else 'record_at and finish/submit, plus completed wall time; readbacks excluded'),
                   clocks='steady wall clock; CLOCK_THREAD_CPUTIME_ID excludes preemption, blocking and driver workers',
                   statistics={side: {phase: distribution([row[phase + '_us'] for row in rows if row['side'] == side])
                                      for phase in phases} for side in binaries},
                   runs=runs)
    (output / 'summary.json').write_text(json.dumps(summary, indent=2) + '\n')
    print(json.dumps(summary['statistics']), flush=True)
    print(json.dumps(ratios), flush=True)
    if over_limit:
        raise SystemExit(f'paired total CPU P95 ratio exceeds {limit:g}')


if __name__ == '__main__':
    main()
