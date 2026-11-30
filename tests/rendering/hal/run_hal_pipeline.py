#!/usr/bin/env python3
"""Compile and execute direct HAL pixel/lifetime contracts on Vulkan or DX12."""
from argparse import ArgumentParser
import os
from pathlib import Path
from shutil import copy2
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT / 'tests'))
from hal_test_support import HEADERS


def main():
    parser = ArgumentParser(description=__doc__)
    parser.add_argument('--library', required=True, type=Path)
    parser.add_argument('--work-dir', required=True, type=Path)
    parser.add_argument('--cxx', default=os.environ.get('CXX', 'c++'))
    parser.add_argument('--backend', choices=('vulkan', 'dx12'), default='vulkan')
    parser.add_argument('--dxc-dir', type=Path, help='Directory containing dxcompiler.dll and dxil.dll')
    args = parser.parse_args()
    library = args.library.resolve(strict=True)
    windows = os.name == 'nt' or Path(args.cxx).suffix == '.exe'
    if args.backend == 'dx12' and not windows:
        parser.error('DX12 requires a Windows compiler')
    if args.dxc_dir and not windows:
        parser.error('--dxc-dir requires a Windows compiler')
    work = args.work_dir.resolve()
    work.mkdir(parents=True, exist_ok=True)
    runtime = work / 'runtime'
    runtime.mkdir(mode=0o700, exist_ok=True)
    binary = work / ('hal-pipeline-outputs.exe' if windows else 'hal-pipeline-outputs')
    source = Path(__file__).with_name('pipeline_outputs.cpp')

    def compiler_path(path):
        if windows and os.name != 'nt':
            return subprocess.check_output(['wslpath', '-w', str(path)], text=True).strip()
        return str(path)

    if args.dxc_dir:
        for name in ('dxcompiler.dll', 'dxil.dll'):
            copy2(args.dxc_dir / name, work / name)
    linker = ['-static-libgcc', '-static-libstdc++',
              '-lws2_32', '-luserenv', '-lntdll', '-ldbghelp', '-lsynchronization',
              '-lbcrypt', '-ladvapi32', '-luser32', '-lshell32', '-lole32'] if windows else [
                  f'-Wl,-rpath,{library.parent}', '-pthread']
    subprocess.run([
        args.cxx, '-std=c++20', '-O2', '-Wall', '-Wextra', '-Werror',
        '-I', compiler_path(HEADERS), compiler_path(source), compiler_path(library),
        *linker, '-o', compiler_path(binary),
    ], check=True, timeout=90)
    run = [str(binary), 'dx12'] if args.backend == 'dx12' else [str(binary)]
    subprocess.run(run, check=True, timeout=90, cwd=work,
                   env={**os.environ, 'XDG_RUNTIME_DIR': str(runtime),
                        'XDG_CACHE_HOME': str(work / 'cache')})


if __name__ == '__main__':
    main()
