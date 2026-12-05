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
    args = parser.parse_args()
    if not 0 <= args.visibility_batches <= 64 or args.texture_run < 0:
        parser.error('expected visibility-batches 0..64 and a nonnegative texture-run')
    phases = ('visibility',) if args.visibility_batches else PHASES
    if not (1 <= args.pairs <= 20 and 1 <= args.samples <= 1000 and
            0 <= args.warmup <= 100 and 1 <= args.instances <= 2200):
        parser.error('expected pairs 1..20, samples 1..1000, warmup 0..100, instances 1..2200')
    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=True)
    binaries = {side: getattr(args, side).resolve(strict=True) for side in ('baseline', 'candidate')}
    common = {key: value for key, value in os.environ.items() if not key.startswith(('PS2_', 'AT1_'))}
    common.update(AT1_TEST_SOFTWARE_ADAPTER='1',
                  PS2_TILE_THREAD='0', LP_NUM_THREADS='4')
    rows, runs = [], []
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
            log = run.stdout + run.stderr
            (output / f'{pair + 1}-{side}.log').write_text(log)
            measured = re.findall(r'BENCH_RECORD index=(\d+) quarter=(\d+) record_us=([\d.]+) finish_submit_us=([\d.]+) record_cpu_us=([\d.]+) finish_submit_cpu_us=([\d.]+) completed_us=([\d.]+)', run.stdout)
            accepted = re.search(r'BENCH_ACCEPT samples=(\d+) warmup=(\d+) original_oracles=2 sampled_oracles=6', run.stdout)
            if (run.returncode or 'Validation Error' in log or '[gpu] graphics API: Vulkan' not in log or
                    not accepted or int(accepted[1]) != args.samples or len(measured) != args.samples):
                raise RuntimeError(f'{side} pair {pair + 1} failed: exit={run.returncode}\n{log[-12000:]}')
            samples = [dict(pair=pair + 1, side=side, index=int(index), quarter=int(quarter),
                            record_us=float(record), finish_submit_us=float(publish),
                            total_us=float(record) + float(publish),
                            record_cpu_us=float(record_cpu), finish_submit_cpu_us=float(publish_cpu),
                            total_cpu_us=float(record_cpu) + float(publish_cpu), completed_us=float(completed))
                       for index, quarter, record, publish, record_cpu, publish_cpu, completed in measured]
            if args.visibility_batches:
                timings = re.findall(r'^BENCH_VISIBILITY index=(\d+) batches=(\d+) completed_us=([\d.]+)', run.stdout, re.M)
                if len(timings) != args.samples or any(int(n) != args.visibility_batches for _, n, _ in timings):
                    raise RuntimeError('missing visibility measurements')
                samples = [dict(pair=pair + 1, side=side, index=int(index), quarter=1+int(index)%3,
                                visibility_us=float(us)) for index, _, us in timings]
            rows.extend(samples)
            result = dict(pair=pair + 1, side=side, process_seconds=time.monotonic() - begin,
                          statistics={phase: distribution([row[phase + '_us'] for row in samples])
                                      for phase in phases},
                          counts=next(line for line in run.stdout.splitlines() if line.startswith('BENCH_COUNTS')))
            runs.append(result)
            print(json.dumps(result), flush=True)
    with (output / 'recording-samples.csv').open('w', newline='') as stream:
        writer = csv.DictWriter(stream, fieldnames=['pair', 'side', 'index', 'quarter',
                                                   *[phase + '_us' for phase in phases]])
        writer.writeheader(); writer.writerows(rows)
    summary = dict(pairs=args.pairs, samples_per_process=args.samples, warmup_per_process=args.warmup,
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


if __name__ == '__main__':
    main()
