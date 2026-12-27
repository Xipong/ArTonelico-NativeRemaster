#!/usr/bin/env python3
"""Compile and execute Vulkan renderer pixel/lifetime contracts on native Vulkan 1.3+."""
from argparse import ArgumentParser
import hashlib
import os
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT / 'tests'))
from native_fixture_build import runtime_core
from vulkan_fixture import HEADERS


def main():
    parser = ArgumentParser(description=__doc__)
    parser.add_argument('--library', required=True, type=Path)
    parser.add_argument('--work-dir', required=True, type=Path)
    parser.add_argument('--cxx', default=os.environ.get('CXX', 'c++'))
    parser.add_argument('--vulkan-cache', action='store_true', help='Exercise persistent pipeline cache on software Vulkan')
    args = parser.parse_args()
    library = args.library.resolve(strict=True)
    windows = os.name == 'nt' or Path(args.cxx).suffix == '.exe'
    work = args.work_dir.resolve()
    work.mkdir(parents=True, exist_ok=True)
    runtime = work / 'runtime'
    runtime.mkdir(mode=0o700, exist_ok=True)
    binary = work / ('vulkan-pipeline-outputs.exe' if windows else 'vulkan-pipeline-outputs')
    source = Path(__file__).with_name('pipeline_outputs.cpp')
    runtime_source = runtime_core() / 'runtime'

    def compiler_path(path):
        if windows and os.name != 'nt':
            return subprocess.check_output(['wslpath', '-w', str(path)], text=True).strip()
        return str(path)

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
        run = [str(binary)]
        subprocess.run(run, check=True, timeout=90, cwd=work, env=env)


def verify_cache(binary, work, env):
    with TemporaryDirectory(prefix='vulkan-cache-', dir=work) as path:
        isolated = Path(path)
        cache = isolated / 'native-vulkan-pipeline-cache.bin'

        def run(mode, *profile):
            probe = subprocess.run([binary, 'vulkan-cache', *profile], cwd=isolated, check=True,
                                   capture_output=True, text=True, timeout=90,
                                   env={**env, 'AT1_VK_PIPELINE_CACHE': mode,
                                        'AT1_VK_GPU_PROFILE': '0', 'MESA_SHADER_CACHE_DISABLE': 'true'})
            print(probe.stderr, end='')
            assert 'PASS ' in probe.stdout, probe.stdout
            return probe.stderr

        # The unconfigured PLAYER path must seed and then reuse the cache.
        first = run('')
        assert 'mode=persist' in first and 'verified_bytes=0' in first and 'export=1' in first
        seeded = cache.read_bytes()
        assert len(seeded) > 40 and seeded[:7] == b'AT1VKPC'
        warm = run('')
        assert 'mode=persist' in warm and f'verified_bytes={len(seeded) - 40}' in warm
        assert 'seed rejected' not in warm and 'export=1' in warm
        before_off = cache.read_bytes()
        off = run('off')
        assert '[at1-vulkan-cache]' not in off and cache.read_bytes() == before_off

        assert 'export=1' in run('record')
        complete = cache.read_bytes()
        assert len(complete) > 40 and complete[:7] == b'AT1VKPC'
        replay = run('replay')
        assert f'verified_bytes={len(complete) - 40}' in replay and 'seed rejected' not in replay
        assert f'initial_blob_bytes={len(complete) - 80} ' in replay
        assert cache.read_bytes() == complete

        # A session with an explicit profile cannot read or overwrite the
        # launch directory's warm cache. No profile means memory only.
        profile = isolated / 'profile'
        profile.mkdir()
        target = profile / cache.name
        assert 'verified_bytes=0' in run('persist', target)
        own = target.read_bytes()
        assert len(own) > 40 and cache.read_bytes() == complete
        assert f'verified_bytes={len(own) - 40}' in run('replay', target)
        assert 'verified_bytes=0' in run('persist', '')
        assert cache.read_bytes() == complete and target.read_bytes() == own
        if os.name != 'nt':
            link = isolated / 'link'
            link.symlink_to(profile, target_is_directory=True)
            skipped = run('persist', link / cache.name)
            assert 'verified_bytes=0' in skipped and 'written_bytes=0' in skipped
            assert target.read_bytes() == own

        cache.write_bytes(complete[:-1])
        assert 'verified_bytes=0' in run('replay')
        assert cache.read_bytes() == complete[:-1]

        foreign = bytes([complete[40] ^ 1]) + complete[41:]
        cache.write_bytes(complete[:8] + hashlib.sha256(foreign).digest() + foreign)
        assert 'seed rejected: native cache/device/driver identity' in run('persist')
        replay = run('replay')
        assert 'seed rejected' not in replay and 'verified_bytes=0' not in replay

        cache.unlink()
        cache.mkdir()
        assert 'written_bytes=0' in run('record')
        assert cache.is_dir()
        assert not list(isolated.glob('*.stage-*'))


if __name__ == '__main__':
    main()
