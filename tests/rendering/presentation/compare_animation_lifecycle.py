#!/usr/bin/env python3
"""Build one actor/skin workload against two local checkouts, compare sampled output and CPU time."""
import argparse
import json
import os
from pathlib import Path
import statistics
import subprocess
import tempfile


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('baseline', type=Path)
    parser.add_argument('candidate', type=Path)
    parser.add_argument('--pairs', type=int, default=6)
    workloads = ('linear', 'mixed', 'bezier', 'actors', 'callbacks', 'held', 'source')
    parser.add_argument('--workload', choices=workloads, action='append')
    args = parser.parse_args()
    if args.pairs < 1:
        parser.error('--pairs must be positive')
    fixture = Path(__file__).resolve().with_name('visual_animation_lifecycle_bench.cpp')
    with tempfile.TemporaryDirectory() as tmp:
        binaries = []
        for side in ('baseline', 'candidate'):
            binary = Path(tmp) / side
            subprocess.run([os.environ.get('CXX', 'g++'), '-std=c++20', '-mavx2', '-O2',
                            '-ffp-contract=off', '-ffunction-sections', '-fdata-sections', '-pthread',
                            '-Inative', '-Iupstream/runtime/runtime/include', '-Iupstream/runtime/engine/include',
                            '-Iupstream/runtime/core/runtime/include', '-Iupstream/runtime/core/engine/include',
                            '-Itests/rendering/geometry', fixture, '-Wl,--gc-sections', '-o', binary], cwd=getattr(args, side), check=True)
            binaries.append(binary)
        results = {}
        for workload in args.workload or workloads:
            hashes = set()
            rows = {}
            for pair in range(args.pairs):
                for binary in (binaries if pair % 2 == 0 else reversed(binaries)):
                    output = subprocess.check_output([binary, workload], text=True).splitlines()
                    label, digest = output.pop().split()
                    expected_samples = 100 if workload == 'actors' else 40
                    if label != 'hash' or len(output) != expected_samples:
                        raise ValueError(f'incomplete {workload} run')
                    hashes.add(digest)
                    if len(hashes) > 1:
                        raise ValueError(f'{workload} produced different sampled output')
                    for line in output:
                        phase, micros = line.split()
                        rows.setdefault(phase, {}).setdefault(binary.name, []).append(float(micros))
            result = {'hash': hashes.pop()}
            for phase, times in rows.items():
                result[phase] = {side: {'mean_us': statistics.mean(v), 'median_us': statistics.median(v),
                                        'samples': len(v)} for side, v in times.items()}
                result[phase]['speedup'] = sum(times['baseline']) / sum(times['candidate'])
            results[workload] = result
        print(json.dumps(results, indent=2))


if __name__ == '__main__':
    main()
