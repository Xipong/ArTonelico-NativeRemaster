#!/usr/bin/env python3
"""Compile and execute direct-HAL pixel/lifetime contracts on a Vulkan adapter."""
from argparse import ArgumentParser
import os
from pathlib import Path
import subprocess

ROOT = Path(__file__).resolve().parents[3]


def main():
    parser = ArgumentParser(description=__doc__)
    parser.add_argument('--library', required=True, type=Path)
    parser.add_argument('--work-dir', required=True, type=Path)
    parser.add_argument('--cxx', default=os.environ.get('CXX', 'c++'))
    args = parser.parse_args()
    library = args.library.resolve(strict=True)
    work = args.work_dir.resolve()
    work.mkdir(parents=True, exist_ok=True)
    runtime = work / 'runtime'
    runtime.mkdir(mode=0o700, exist_ok=True)
    binary = work / 'hal-pipeline-outputs'
    subprocess.run([
        args.cxx, '-std=c++20', '-O2', '-Wall', '-Wextra', '-Werror',
        '-I', str(ROOT / 'third_party/webgpu-headers/include'),
        str(Path(__file__).with_name('pipeline_outputs.cpp')), str(library),
        f'-Wl,-rpath,{library.parent}', '-pthread', '-o', str(binary),
    ], check=True, timeout=90)
    subprocess.run([str(binary)], check=True, timeout=90,
                   env={**os.environ, 'XDG_RUNTIME_DIR': str(runtime),
                        'XDG_CACHE_HOME': str(work / 'cache')})


if __name__ == '__main__':
    main()
