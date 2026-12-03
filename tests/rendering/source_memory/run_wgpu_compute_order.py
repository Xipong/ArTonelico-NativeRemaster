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
from hal_test_support import HEADERS, library_path


def windows(path):
    return subprocess.check_output(['wslpath', '-w', str(path.resolve())], text=True).strip()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--backend', choices=('vulkan-cpu', 'vulkan'), default='vulkan-cpu')
    parser.add_argument('--sdk-root', type=Path, help='Windows llvm-mingw toolchain root (WSL)')
    parser.add_argument('--work-dir', type=Path, default=Path(os.environ.get('AGENT_OBJ_DIR', ROOT / 'build/hal-compute')))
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
    source = Path(__file__).with_name('wgpu_compute_order.cpp')
    binary = work / ('hal-compute.exe' if args.sdk_root else 'hal-compute')
    if args.sdk_root:
        sys.path.insert(0, str(ROOT / 'tools'))
        from build_vulkan_hal import build, shared_cache_dir, WINDOWS_TARGET
        cxx = args.sdk_root / 'llvm-mingw/llvm-mingw-20260616-ucrt-x86_64/bin/clang++.exe'
        cache = shared_cache_dir(args.sdk_root / 'at1-hal-target')
        library = build(target=WINDOWS_TARGET, target_dir=cache, linker=cxx)
        command = [str(cxx), '-O3', '-std=c++20', '-I', windows(HEADERS),
                   '-static-libgcc', '-static-libstdc++', windows(source), windows(library),
                   '-lws2_32', '-luserenv', '-lntdll', '-ldbghelp', '-lsynchronization',
                   '-lbcrypt', '-ladvapi32', '-luser32', '-lshell32', '-lole32',
                   '-o', windows(binary)]
    else:
        library = library_path()
        command = [os.environ.get('CXX', 'g++'), '-O2', '-std=c++20', '-I', str(HEADERS),
                   str(source), str(library), '-Wl,-rpath,' + str(library.parent),
                   '-pthread', '-o', str(binary)]
    subprocess.run(command, check=True)
    resource_source = source.with_name('hal_resource_order.cpp')
    resource_binary = binary.with_name('hal-resource-order' + binary.suffix)
    path = windows if args.sdk_root else str
    resource_command = [path(resource_source) if arg == path(source)
                        else path(resource_binary) if arg == path(binary) else arg
                        for arg in command]
    if args.surface_x11:
        resource_command.extend(('-DAT1_TEST_XLIB=1', '-lX11'))
    subprocess.run(resource_command, check=True)
    resource_log = out / f'{args.backend}-resources.log'
    argv = [str(resource_binary), args.backend]
    if args.surface_x11:
        argv.append('surface-x11')
    try:
        with resource_log.open('w') as log:
            for round_index in range(args.resource_rounds):
                print(f'Resource round {round_index + 1}/{args.resource_rounds}', file=log, flush=True)
                subprocess.run(argv, cwd=work, stdout=log, stderr=log, check=True, timeout=60)
    except (subprocess.CalledProcessError, subprocess.TimeoutExpired):
        print(resource_log.read_text(errors='replace'), file=sys.stderr)
        raise
    samples = {}
    for case in ('split', 'grouped', 'debug'):
        times = []
        for round_index in range(args.rounds):
            label = f'{args.backend}-{case}-{round_index + 1}'
            argv = [str(binary), args.backend]
            if case != 'split':
                argv.append(case)
            with (out / f'{label}.csv').open('w') as data, (out / f'{label}.log').open('w') as log:
                subprocess.run(argv, cwd=work, stdout=data, stderr=log, check=True)
            rows = (out / f'{label}.csv').read_text().splitlines()
            if len(rows) != 120:
                raise RuntimeError(f'{label}: expected 120 checked readbacks')
            times.extend(int(row.split(',')[1]) / 1e6 for row in rows[20:])
        samples[case] = {'samples': len(times), 'p50_ms': median(times),
                         'p95_ms': quantiles(times, n=100)[94]}
    report = {'implementation': 'native-vulkan', 'backend': args.backend,
              'scope': 'Finish CPU time in the isolated compute fixture; not game FPS',
              'resource_order': 'passed',
              'resource_rounds': args.resource_rounds,
              'cases': samples}
    (out / 'compute-order.json').write_text(json.dumps(report, indent=2) + '\n')
    print(json.dumps(report, indent=2))


if __name__ == '__main__':
    main()
