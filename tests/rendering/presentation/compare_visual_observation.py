#!/usr/bin/env python3
"""Compare production World sampling CPU cost and exact sample digests between two checkouts."""
import argparse
import json
import os
from pathlib import Path
import statistics
import subprocess


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('baseline', type=Path)
    parser.add_argument('candidate', type=Path)
    parser.add_argument('--sdk', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--objects', type=int, default=2048)
    parser.add_argument('--samples', type=int, default=120)
    parser.add_argument('--warmup', type=int, default=12)
    parser.add_argument('--pairs', type=int, default=5)
    args = parser.parse_args()
    if not 1 <= args.pairs <= 100:
        parser.error('--pairs must be between 1 and 100')
    args.output.mkdir(parents=True, exist_ok=True)
    fixture = Path(__file__).resolve().with_name('visual_observation_bench.cpp')
    sdk = args.sdk.resolve(strict=True)
    binaries = []
    for side in ('baseline', 'candidate'):
        root = getattr(args, side).resolve(strict=True)
        runtime = root / 'upstream/runtime'
        binary = (args.output / side).resolve()
        command = [os.environ.get('CXX', 'clang++'), '-std=c++20', '-O2', '-ffp-contract=off',
                   '-ffunction-sections', '-fdata-sections', '-pthread',
                   '-I' + str(root / 'native'), '-I' + str(runtime / 'runtime/include'),
                   '-I' + str(runtime / 'runtime/src'), '-I' + str(runtime / 'engine/include'),
                   '-I' + str(sdk / 'include'), str(fixture),
                   str(runtime / 'runtime/src/render/gpu/scene/visual_sampling.cpp'),
                   '-Wl,--gc-sections', str(sdk / 'lib/libat1_vulkan.so'),
                   '-Wl,-rpath,' + str(sdk / 'lib'), '-o', str(binary)]
        subprocess.run(command, check=True, timeout=180)
        binaries.append(binary)
    results = {}
    for traversals in (1, 2, 3):
        hashes = set()
        times = {}
        for pair in range(args.pairs):
            for binary in binaries if pair % 2 == 0 else reversed(binaries):
                raw = subprocess.check_output(
                    [binary, str(args.objects), str(args.warmup), str(args.samples), str(traversals)],
                    text=True, timeout=120)
                (args.output / f'{binary.name}-{traversals}-{pair}.log').write_text(raw)
                output = raw.splitlines()
                label, digest = output.pop().split()
                if label != 'hash' or len(output) != args.samples:
                    raise ValueError('incomplete observation benchmark')
                hashes.add(digest)
                if len(hashes) != 1:
                    raise ValueError(f'{traversals} traversals changed sampled values')
                rows = times.setdefault(binary.name, {'cpu_us': [], 'wall_us': []})
                for line in output:
                    label, cpu, wall = line.split()
                    if label != 'sample':
                        raise ValueError(f'unexpected observation sample: {line}')
                    rows['cpu_us'].append(float(cpu))
                    rows['wall_us'].append(float(wall))
        results[traversals] = {'hash': hashes.pop(), 'sides': {
            side: {metric: {'mean': statistics.mean(values), 'median': statistics.median(values),
                            'samples': len(values)} for metric, values in rows.items()}
            for side, rows in times.items()}}
        results[traversals]['cpu_speedup'] = statistics.mean(times['baseline']['cpu_us']) / statistics.mean(times['candidate']['cpu_us'])
        results[traversals]['cpu_median_speedup'] = statistics.median(times['baseline']['cpu_us']) / statistics.median(times['candidate']['cpu_us'])
    report = {'objects': args.objects, 'outputs': args.samples, 'warmup': args.warmup,
              'pairs': args.pairs, 'traversals': results}
    text = json.dumps(report, indent=2)
    (args.output / 'comparison.json').write_text(text + '\n')
    print(text)


if __name__ == '__main__':
    main()
