"""Run ordered native Vulkan compute, readback and optional X11 presentation."""
import argparse
import json
import os
from pathlib import Path
from statistics import median, quantiles
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT / 'tests'))
from vulkan_fixture import HEADERS, library_path


def windows(path):
    return subprocess.check_output(['wslpath', '-w', str(path.resolve())], text=True).strip()


def check_validation(log, offset=0, expect=()):
    # The layer can diagnose invalid image layout/synchronization and still
    # return VK_SUCCESS. Warnings are not errors; no layer is required.
    missing = set(expect)
    with log.open(errors='replace') as stream:
        stream.seek(offset)
        for line in stream:
            missing.discard(line.rstrip())
            if line.startswith(('Validation Error:', '[at1-vulkan-validation] ERROR:')):
                raise RuntimeError(f'{log}: {line.rstrip()}')
    if missing:
        raise RuntimeError(f'{log}: missing resource results {sorted(missing)}')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--backend', choices=('vulkan-cpu', 'vulkan'), default='vulkan-cpu')
    parser.add_argument('--sdk-root', type=Path, help='Windows llvm-mingw toolchain root (WSL)')
    parser.add_argument('--work-dir', type=Path, default=Path(os.environ.get('AGENT_OBJ_DIR', ROOT / 'build/vulkan-compute')))
    parser.add_argument('--rounds', type=int, default=1)
    parser.add_argument('--resource-rounds', type=int, default=1,
                        help='independent resource/WSI processes; stop at the first failure')
    parser.add_argument('--surface-x11', action='store_true', help='also exercise an X11 swapchain')
    args = parser.parse_args()
    if args.surface_x11 and (args.sdk_root or sys.platform != 'linux'):
        parser.error('--surface-x11 requires Linux Vulkan')
    if args.rounds < 1:
        parser.error('--rounds must be positive')
    if args.resource_rounds < 1:
        parser.error('--resource-rounds must be positive')
    work = args.work_dir.resolve()
    work.mkdir(parents=True, exist_ok=True)
    out = Path(os.environ.get('AGENT_OUT_DIR', work))
    out.mkdir(parents=True, exist_ok=True)
    if args.sdk_root:
        sys.path.insert(0, str(ROOT / 'tools'))
        from build_vulkan import build, shared_cache_dir, WINDOWS_TARGET
        cxx = args.sdk_root / 'llvm-mingw/llvm-mingw-20260616-ucrt-x86_64/bin/clang++.exe'
        cache = shared_cache_dir(args.sdk_root / 'at1-vulkan-target')
        library = build(target=WINDOWS_TARGET, target_dir=cache, linker=cxx)
        compiler = [str(cxx), '-O3', '-std=c++20', '-I', windows(HEADERS),
                    '-static-libgcc', '-static-libstdc++']
        link = [windows(library), '-lws2_32', '-luserenv', '-lntdll', '-ldbghelp', '-lsynchronization',
                '-lbcrypt', '-ladvapi32', '-luser32', '-lshell32', '-lole32']
    else:
        library = library_path()
        compiler = [os.environ.get('CXX', 'g++'), '-O2', '-std=c++20', '-I', str(HEADERS)]
        link = [str(library), '-Wl,-rpath,' + str(library.parent), '-pthread']

    def compile_probe(source, name, *extra):
        path = windows if args.sdk_root else str
        target = work / (name + '.exe' if args.sdk_root else name)
        subprocess.run([*compiler, path(Path(__file__).with_name(source)), *link, '-o', path(target), *extra],
                       check=True)
        return target

    binary = compile_probe('vulkan_compute_order.cpp', 'vulkan-compute')
    x11 = ('-DAT1_TEST_XLIB=1', '-lX11') if args.surface_x11 else ()
    resource_binary = compile_probe('vulkan_resource_order.cpp', 'vulkan-resource-order', *x11)
    resource_log = out / f'{args.backend}-resources.log'
    argv = [str(resource_binary), args.backend]
    expect = ['PASS Vulkan renderer resource semantics']
    if args.surface_x11:
        argv.append('surface-x11')
        expect.append('PASS X11 swapchain discard, direct reacquisition, reconfiguration and present')
    try:
        with resource_log.open('w') as log:
            for round_index in range(args.resource_rounds):
                print(f'Resource round {round_index + 1}/{args.resource_rounds}', file=log, flush=True)
                offset = log.tell()
                subprocess.run(argv, cwd=work, stdout=log, stderr=log, check=True, timeout=60)
                check_validation(resource_log, offset, expect)
    except (subprocess.CalledProcessError, subprocess.TimeoutExpired):
        print(resource_log.read_text(errors='replace'), file=sys.stderr)
        raise
    samples = {}
    for case in ('dependent', 'grouped', 'debug'):
        times = {phase: [] for phase in ('record', 'finish', 'submit', 'total')}
        for round_index in range(args.rounds):
            label = f'{args.backend}-{case}-{round_index + 1}'
            argv = [str(binary), args.backend]
            if case != 'dependent':
                argv.append(case)
            with (out / f'{label}.csv').open('w') as data, (out / f'{label}.log').open('w') as log:
                subprocess.run(argv, cwd=work, stdout=data, stderr=log, check=True)
            check_validation(out / f'{label}.log')
            rows = (out / f'{label}.csv').read_text().splitlines()
            if len(rows) != 120:
                raise RuntimeError(f'{label}: expected 120 checked readbacks')
            for trial, row in enumerate(rows):
                index, record, finish, submit = map(int, row.split(','))
                if index != trial or min(record, finish, submit) < 0:
                    raise RuntimeError(f'{label}: invalid readback at trial {trial}: {row}')
                if trial < 20:
                    continue
                for phase, value in zip(times, (record, finish, submit, record + finish + submit)):
                    times[phase].append(value / 1e6)
        samples[case] = {
            phase: {'samples': len(values), 'p50_ms': median(values),
                    'p95_ms': quantiles(values, n=100)[94]}
            for phase, values in times.items()
        }
    report = {'implementation': 'native-vulkan', 'backend': args.backend,
              'scope': 'CPU recording, finish and submission of 82 compute dispatches; excludes GPU wait/readback; not game FPS',
              'resource_order': 'passed',
              'resource_rounds': args.resource_rounds,
              'cases': samples}
    (out / 'compute-order.json').write_text(json.dumps(report, indent=2) + '\n')
    print(json.dumps(report, indent=2))


if __name__ == '__main__':
    main()
