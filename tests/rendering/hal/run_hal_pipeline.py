#!/usr/bin/env python3
"""Compile and execute direct HAL pixel/lifetime contracts on Vulkan or DX12."""
from argparse import ArgumentParser
import hashlib
import os
from pathlib import Path
from shutil import copy2
import subprocess
import sys
from tempfile import TemporaryDirectory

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
    parser.add_argument('--vulkan-cache', action='store_true', help='Exercise persistent pipeline cache on software Vulkan')
    args = parser.parse_args()
    library = args.library.resolve(strict=True)
    windows = os.name == 'nt' or Path(args.cxx).suffix == '.exe'
    if args.backend == 'dx12' and not windows:
        parser.error('DX12 requires a Windows compiler')
    if args.dxc_dir and not windows:
        parser.error('--dxc-dir requires a Windows compiler')
    if args.vulkan_cache and args.backend != 'vulkan':
        parser.error('--vulkan-cache requires Vulkan')
    work = args.work_dir.resolve()
    work.mkdir(parents=True, exist_ok=True)
    runtime = work / 'runtime'
    runtime.mkdir(mode=0o700, exist_ok=True)
    binary = work / ('hal-pipeline-outputs.exe' if windows else 'hal-pipeline-outputs')
    source = Path(__file__).with_name('pipeline_outputs.cpp')
    runtime_source = ROOT / 'upstream/runtime/runtime'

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
        '-I', compiler_path(HEADERS), '-I', compiler_path(ROOT / 'native'),
        '-I', compiler_path(runtime_source / 'include'), '-I', compiler_path(runtime_source / 'src/render/gpu'),
        compiler_path(source), compiler_path(runtime_source / 'src/os.cpp'), compiler_path(library),
        *linker, '-o', compiler_path(binary),
    ], check=True, timeout=90)
    env = {**os.environ, 'XDG_RUNTIME_DIR': str(runtime), 'XDG_CACHE_HOME': str(work / 'cache')}
    if args.vulkan_cache:
        verify_cache(binary, work, env)
    else:
        run = [str(binary), 'dx12'] if args.backend == 'dx12' else [str(binary)]
        subprocess.run(run, check=True, timeout=90, cwd=work, env=env)


def verify_cache(binary, work, env):
    with TemporaryDirectory(prefix='vulkan-cache-', dir=work) as path:
        isolated = Path(path)
        cache = isolated / 'native-vulkan-pipeline-cache.bin'

        def run(mode):
            probe = subprocess.run([binary, 'vulkan-cache'], cwd=isolated, check=True,
                                   capture_output=True, text=True, timeout=90,
                                   env={**env, 'AT1_HAL_PIPELINE_CACHE': mode,
                                        'AT1_HAL_GPU_PROFILE': '0', 'MESA_SHADER_CACHE_DISABLE': 'true'})
            print(probe.stderr, end='')
            assert 'PASS ' in probe.stdout, probe.stdout
            return probe.stderr

        assert 'export=1' in run('record')
        complete = cache.read_bytes()
        assert len(complete) > 40 and complete[:7] == b'AT1VKPC'
        replay = run('replay')
        assert f'verified_bytes={len(complete) - 40}' in replay and 'seed rejected' not in replay
        assert f'initial_blob_bytes={len(complete) - 56} ' in replay
        assert cache.read_bytes() == complete

        cache.write_bytes(complete[:-1])
        assert 'verified_bytes=0' in run('replay')
        assert cache.read_bytes() == complete[:-1]

        foreign = bytes([complete[40] ^ 1]) + complete[41:]
        cache.write_bytes(complete[:8] + hashlib.sha256(foreign).digest() + foreign)
        assert 'seed rejected: device or driver identity' in run('persist')
        replay = run('replay')
        assert 'seed rejected' not in replay and 'verified_bytes=0' not in replay

        cache.unlink()
        cache.mkdir()
        assert 'written_bytes=0' in run('record')
        assert cache.is_dir()
        assert not list(isolated.glob('*.stage-*'))


if __name__ == '__main__':
    main()
