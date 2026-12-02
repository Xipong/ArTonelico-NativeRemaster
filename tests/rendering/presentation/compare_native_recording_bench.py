#!/usr/bin/env python3
"""Alternate warmed baseline/candidate processes and summarize CPU record_sample time.

Each binary validates its original and sampled RGBA/D32 outside the timer.
The main metric isolates CPU recording. Additional host and queue-completed
timers expose any work shifted into finish/submit or GPU retirement. Encoder
creation and readback are excluded. None of these metrics is whole-frame FPS.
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
    parser.add_argument('--baseline-mode', choices=('direct', 'indirect', 'adaptive'), default='adaptive')
    parser.add_argument('--candidate-mode', choices=('direct', 'indirect', 'adaptive'), default='adaptive')
    parser.add_argument('--grouping', choices=('coherent', 'fragmented'), default='coherent',
                        help='shared depth state or alternating strict/non-strict depth singleton buckets')
    args = parser.parse_args()
    if not (1 <= args.pairs <= 20 and 1 <= args.samples <= 1000 and
            0 <= args.warmup <= 100 and 1 <= args.instances <= 2200):
        parser.error('expected pairs 1..20, samples 1..1000, warmup 0..100, instances 1..2200')
    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=True)
    binaries = {side: getattr(args, side).resolve(strict=True) for side in ('baseline', 'candidate')}
    modes = {side: getattr(args, side + '_mode') for side in binaries}
    common = {key: value for key, value in os.environ.items() if not key.startswith(('PS2_', 'AT1_'))}
    common.update(PS2_GPU_BACKEND='vulkan', AT1_TEST_SOFTWARE_ADAPTER='1',
                  PS2_TILE_THREAD='0', PS2_GPU_SUBMIT_THREAD='0', LP_NUM_THREADS='4')
    rows, runs = [], []
    for pair in range(args.pairs):
        order = ('baseline', 'candidate') if pair % 2 == 0 else ('candidate', 'baseline')
        for side in order:
            work = output / side
            (work / 'run').mkdir(parents=True, exist_ok=True)
            env = common | dict(XDG_RUNTIME_DIR=str(work / 'run'), XDG_CACHE_HOME=str(work / 'cache'))
            command = [str(binaries[side]), str(args.samples), str(args.warmup), str(args.instances),
                       modes[side], args.grouping]
            begin = time.monotonic()
            run = subprocess.run(command, env=env, capture_output=True, text=True,
                                 timeout=max(180, args.samples * 3))
            log = run.stdout + run.stderr
            (output / f'{pair + 1}-{side}.log').write_text(log)
            measured = re.findall(r'BENCH_RECORD index=(\d+) quarter=(\d+) us=([\d.]+) '
                                  r'submit_us=([\d.]+) completed_us=([\d.]+)', run.stdout)
            accepted = re.search(r'BENCH_ACCEPT samples=(\d+) warmup=(\d+) original_oracles=2 sampled_oracles=6', run.stdout)
            if (run.returncode or 'Validation Error' in log or 'on Vulkan' not in log or
                    not accepted or int(accepted[1]) != args.samples or len(measured) != args.samples):
                raise RuntimeError(f'{side} pair {pair + 1} failed: exit={run.returncode}\n{log[-12000:]}')
            values = [float(value) for _, _, value, _, _ in measured]
            rows.extend(dict(pair=pair + 1, side=side, index=int(index), quarter=int(quarter),
                             us=float(value), submit_us=float(submit), completed_us=float(completed))
                        for index, quarter, value, submit, completed in measured)
            result = dict(pair=pair + 1, side=side, process_seconds=time.monotonic() - begin,
                          statistics=distribution(values),
                          host_encode_submit=distribution([float(value) for _, _, _, value, _ in measured]),
                          queue_completed=distribution([float(value) for _, _, _, _, value in measured]),
                          counts=next(line for line in run.stdout.splitlines() if line.startswith('BENCH_COUNTS')))
            runs.append(result)
            print(json.dumps(result), flush=True)
    with (output / 'recording-samples.csv').open('w', newline='') as stream:
        writer = csv.DictWriter(stream, fieldnames=['pair', 'side', 'index', 'quarter', 'us', 'submit_us', 'completed_us'])
        writer.writeheader(); writer.writerows(rows)
    summary = dict(pairs=args.pairs, samples_per_process=args.samples, warmup_per_process=args.warmup,
                   instances=args.instances, modes=modes, grouping=args.grouping,
                   lp_num_threads=4, percentile='linear interpolation; no samples dropped',
                   scope='CPU record_sample only; encoder creation/finish, submit, waits and readbacks excluded',
                   statistics={side: distribution([row['us'] for row in rows if row['side'] == side]) for side in binaries},
                   host_encode_submit={side: distribution([row['submit_us'] for row in rows if row['side'] == side]) for side in binaries},
                   queue_completed={side: distribution([row['completed_us'] for row in rows if row['side'] == side]) for side in binaries},
                   runs=runs)
    (output / 'summary.json').write_text(json.dumps(summary, indent=2) + '\n')
    print(json.dumps(summary['statistics']), flush=True)


if __name__ == '__main__':
    main()
