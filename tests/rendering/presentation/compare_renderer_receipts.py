#!/usr/bin/env python3
"""Serial three-way renderer measurements; no frame skipping or pacing changes."""
import argparse
import hashlib
import json
import math
import os
from pathlib import Path
import resource
import statistics
import subprocess
import time


def sha(path):
    return hashlib.sha256(Path(path).read_bytes()).hexdigest()


def distribution(values):
    ordered = sorted(values)
    return dict(n=len(values), mean=statistics.fmean(values), median=statistics.median(values),
                p95=ordered[math.ceil(.95*len(values))-1], maximum=ordered[-1])


def fields(line):
    return dict(item.split('=', 1) for item in line.split()[1:])


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--binaries', type=Path, required=True)
    p.add_argument('--output', type=Path, required=True)
    p.add_argument('--rounds', type=int, default=3)
    p.add_argument('--rigid-samples', type=int, default=24)
    p.add_argument('--rigid-warmup', type=int, default=8)
    p.add_argument('--meshes', type=int, default=128)
    p.add_argument('--dense-batches', type=int, default=8)
    p.add_argument('--dense-warmup', type=int, default=2)
    p.add_argument('--dense-instances', type=int, default=128)
    p.add_argument('--cpu-affinity', help='comma-separated CPUs inherited by every measured process')
    p.add_argument('--case', choices=('rigid-cycle', 'rigid-stream', 'dense'), action='append')
    args = p.parse_args()
    if args.cpu_affinity:
        selected = {int(cpu) for cpu in args.cpu_affinity.split(',')}
        if not selected or not selected <= os.sched_getaffinity(0):
            p.error('cpu-affinity must select available CPUs')
        os.sched_setaffinity(0, selected)
    binaries = json.loads(args.binaries.read_text())
    sides = list(binaries)
    assert 2 <= len(sides) <= 3
    cases = args.case or ['rigid-cycle', 'rigid-stream', 'dense']
    out = args.output.resolve()
    out.mkdir(parents=True, exist_ok=False)
    env = {k: v for k, v in os.environ.items() if not k.startswith(('AT1_', 'PS2_'))}
    env.update(AT1_TEST_SOFTWARE_ADAPTER='1', LP_NUM_THREADS='4', PS2_TILE_THREAD='0')
    report = dict(scope='Source publication through Vulkan completion on llvmpipe; no game simulation or WSI.',
                  cpu_affinity=sorted(os.sched_getaffinity(0)), lp_num_threads=4,
                  clocks=dict(rigid_process_cpu='CLOCK_PROCESS_CPUTIME_ID through fence; includes driver workers; excludes initialization, pixel checks and warmup',
                              whole_child_cpu='RUSAGE_CHILDREN user+system delta, serial isolated child; includes initialization, pixel checks, warmup and teardown',
                              dense_completion='four-frame source publication/submit batch through completion fence'),
                  parameters={k: v for k, v in vars(args).items() if k not in ('binaries', 'output')},
                  binaries={side: {kind: dict(path=str(Path(path).resolve()), sha256=sha(path))
                                    for kind, path in paths.items()} for side, paths in binaries.items()},
                  runs=[], pixel_receipts={})
    expected_pixels = {}
    expected_device = None

    def run(side, case, round_index, pixel_only=False):
        nonlocal expected_device
        binary = binaries[side]['dense' if case == 'dense' else 'rigid']
        if case == 'dense':
            argv = (['native-pc-world-pixels', str(args.dense_instances)] if pixel_only else
                    ['native-pc-world-bench', str(args.dense_warmup), str(args.dense_batches), str(args.dense_instances)])
        else:
            argv = [str(args.rigid_samples), str(args.rigid_warmup), str(args.meshes), 'perspective', case.split('-')[1], 'forward']
        work = out / side
        work.mkdir(exist_ok=True)
        runtime = work / 'runtime'
        runtime.mkdir(exist_ok=True)
        child_env = env | dict(XDG_RUNTIME_DIR=str(runtime), XDG_CACHE_HOME=str(work / 'cache'))
        before = resource.getrusage(resource.RUSAGE_CHILDREN)
        begin = time.monotonic()
        result = subprocess.run([binary, *argv], env=child_env, capture_output=True, text=True, timeout=600)
        elapsed = time.monotonic()-begin
        after = resource.getrusage(resource.RUSAGE_CHILDREN)
        log = result.stdout + result.stderr
        log_name = f'{round_index}-{case}-{side}' + ('-pixels' if pixel_only else '') + '.log'
        (out / log_name).write_text(log)
        if result.returncode or '[at1-vulkan-validation] ERROR:' in log or 'Validation Error' in log:
            raise RuntimeError(f'{log_name} failed ({result.returncode}):\n{log[-10000:]}')
        device = next((line for line in result.stderr.splitlines() if line.startswith('[gpu] Vulkan:')), None)
        if not device or (expected_device and device != expected_device):
            raise RuntimeError('Different or missing Vulkan adapter identity')
        expected_device = device
        row = dict(side=side, case=case, round=round_index, log=log_name,
                   child_wall_s=elapsed, child_user_cpu_s=after.ru_utime-before.ru_utime,
                   child_system_cpu_s=after.ru_stime-before.ru_stime,
                   child_process_cpu_s=(after.ru_utime+after.ru_stime)-(before.ru_utime+before.ru_stime))
        if case == 'dense':
            if pixel_only:
                pixels = next(line for line in result.stdout.splitlines() if line.startswith('WORLD_PIXELS '))
                if expected_pixels.setdefault(case, pixels) != pixels:
                    raise RuntimeError('Dense RGBA/D32 differ across revisions')
                report['pixel_receipts'][side] = pixels
                return
            measured = [line.split() for line in result.stdout.splitlines() if line.startswith('WORLD_FRAME ')]
            batches = [line.split() for line in result.stdout.splitlines() if line.startswith('WORLD_BATCH ')]
            assert len(measured) == 4*args.dense_batches and len(batches) == args.dense_batches
            assert all(int(x[1]) == 4 for x in batches)
            row['statistics'] = dict(record_thread_cpu_ms=distribution([float(x[4]) for x in measured]),
                                     record_submit_wall_ms=distribution([float(x[3]) for x in measured]),
                                     complete_ms=distribution([float(x[2])/4 for x in batches]))
            row['counts'] = fields(next(line for line in result.stdout.splitlines() if line.startswith('WORLD_COUNTS ')))
            row['samples'] = dict(frames=measured, batches=batches)
        else:
            pixels = '\n'.join(line for line in result.stdout.splitlines() if line.startswith('RIGID_PLANES '))
            assert len(pixels.splitlines()) == 3
            if expected_pixels.setdefault(case, pixels) != pixels:
                raise RuntimeError('Rigid RGBA/R32/D32 differ across revisions')
            measured = [fields(line) for line in result.stdout.splitlines() if line.startswith('RIGID_RECORD ')]
            accepted = fields(next(line for line in result.stdout.splitlines() if line.startswith('RIGID_ACCEPT ')))
            assert int(accepted['samples']) == len(measured) == args.rigid_samples
            assert int(accepted['meshes']) == args.meshes and int(accepted['triangles']) == args.meshes*64
            assert all(int(x['vertices']) == args.meshes*192 for x in measured)
            row['statistics'] = {key: distribution([float(x[source])/1000 for x in measured]) for key, source in
                                 [('record_thread_cpu_ms', 'record_cpu_us'), ('submit_thread_cpu_ms', 'finish_submit_cpu_us'),
                                  ('complete_ms', 'complete_us'), ('warmed_process_cpu_ms', 'process_cpu_us')]}
            row['samples'] = measured
            row['pixel_receipts'] = pixels
            row['accepted'] = accepted
        report['runs'].append(row)
        (out / 'report.json').write_text(json.dumps(report, indent=2)+'\n')
        print(json.dumps({key: value for key, value in row.items() if key not in ('samples', 'pixel_receipts')}), flush=True)

    if 'dense' in cases:
        for side in sides:
            run(side, 'dense', 0, pixel_only=True)
    for round_index in range(args.rounds):
        ordered = sides[round_index % len(sides):] + sides[:round_index % len(sides)]
        for case in cases:
            for side in ordered:
                run(side, case, round_index+1)
    report['adapter'] = expected_device
    report['aggregate'] = {}
    for case in cases:
        report['aggregate'][case] = {}
        for side in sides:
            selected = [r for r in report['runs'] if r['case'] == case and r['side'] == side]
            if case == 'dense':
                frames = [x for r in selected for x in r['samples']['frames']]
                batches = [x for r in selected for x in r['samples']['batches']]
                stats = dict(record_thread_cpu_ms=distribution([float(x[4]) for x in frames]),
                             record_submit_wall_ms=distribution([float(x[3]) for x in frames]),
                             complete_ms=distribution([float(x[2])/4 for x in batches]))
            else:
                frames = [x for r in selected for x in r['samples']]
                stats = {key: distribution([float(x[source])/1000 for x in frames]) for key, source in
                         [('record_thread_cpu_ms', 'record_cpu_us'), ('submit_thread_cpu_ms', 'finish_submit_cpu_us'),
                          ('complete_ms', 'complete_us'), ('warmed_process_cpu_ms', 'process_cpu_us')]}
            stats['whole_child_process_cpu_s'] = distribution([r['child_process_cpu_s'] for r in selected])
            stats['whole_child_wall_s'] = distribution([r['child_wall_s'] for r in selected])
            report['aggregate'][case][side] = stats
    (out / 'report.json').write_text(json.dumps(report, indent=2)+'\n')
    print(json.dumps(report['aggregate'], indent=2), flush=True)


if __name__ == '__main__':
    main()
