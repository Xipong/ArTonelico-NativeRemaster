#!/usr/bin/env python3
"""Compare production EE dispatch sources on a CPU-only synthetic entry stream.

Use agent-storage run and pass --work-dir "$AGENT_OBJ_DIR" inside its child.
This measures the entry ABI and lookup, not guest execution or frame time.
"""
import argparse
import os
from pathlib import Path
import shlex
from statistics import median
import subprocess

ROOT = Path(__file__).resolve().parents[1]
RUNTIME = ROOT / 'upstream/runtime/runtime'
CORE = RUNTIME.parent / 'core'
DISPATCH = CORE / 'runtime/src/dispatch.cpp'


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--baseline', required=True, help='Git revision of dispatch.cpp to compare')
    parser.add_argument('--work-dir', type=Path, required=True)
    args = parser.parse_args()
    work = args.work_dir.resolve()
    work.mkdir(parents=True, exist_ok=True)
    compiler = shlex.split(os.environ.get('CXX', 'clang++'))
    baseline = work / 'baseline_dispatch.cpp'
    ref = subprocess.check_output(['git', 'rev-parse', '--verify', '--end-of-options',
                                   f'{args.baseline}^{{commit}}'], cwd=ROOT, text=True).strip()
    pin = subprocess.check_output(['git', 'ls-tree', ref, 'upstream/runtime/core'], cwd=ROOT, text=True)
    if pin.startswith('160000 commit '):
        baseline.write_bytes(subprocess.check_output(
            ['git', 'show', f'{pin.split()[2]}:runtime/src/dispatch.cpp'], cwd=CORE))
    else:
        baseline.write_bytes(subprocess.check_output(
            ['git', 'show', f'{ref}:upstream/runtime/runtime/src/dispatch.cpp'], cwd=ROOT))
    executables = {}
    for name, source in [('baseline', baseline), ('candidate', DISPATCH)]:
        exe = work / f'dispatch-{name}'
        subprocess.run([*compiler, '-std=c++20', '-O3', '-Wall', '-Wextra', '-Werror',
                        '-I' + str(RUNTIME / 'include'), '-I' + str(RUNTIME / 'src'),
                        '-I' + str(CORE / 'runtime/include'),
                        str(ROOT / 'tests/static_dispatch_cpu.cpp'), str(source), '-o', str(exe)],
                       check=True, timeout=90)
        executables[name] = exe
    print(f'Baseline {ref}; 8,388,608 successful lookups per sample; median of 9 A/B pairs')
    for workload in ('dispatch', 'call'):
        samples = {name: [] for name in executables}
        for i in range(9):
            for name in (list(executables) if i % 2 == 0 else list(reversed(executables))):
                result = subprocess.check_output([executables[name], f'bench-{workload}'],
                                                 text=True, timeout=15)
                samples[name].append(float(result))
        old, new = (median(samples[name]) for name in executables)
        print(f'{workload}: {old:.3f} -> {new:.3f} ns/lookup ({(new / old - 1):+.1%}); '
              f'ranges baseline {min(samples["baseline"]):.3f}–{max(samples["baseline"]):.3f}, '
              f'candidate {min(samples["candidate"]):.3f}–{max(samples["candidate"]):.3f}')


if __name__ == '__main__':
    main()
