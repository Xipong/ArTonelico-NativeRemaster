"""Locate and verify the Vulkan renderer SDK for native GPU fixtures."""
from __future__ import annotations

import os
from pathlib import Path
import sys

from native_fixture_build import NativeProgram, runtime_core

ROOT = Path(__file__).resolve().parents[1]
HEADERS = runtime_core() / 'engine/vulkan/include'

def sdk_root():
    root = os.environ.get('AT1_LINUX_VULKAN_ROOT')
    return Path(root).resolve() if root else ROOT / 'build/vulkan-sdk'

def library_path():
    suffix = ('at1_vulkan.dll' if os.name == 'nt' else
              'libat1_vulkan.dylib' if sys.platform == 'darwin' else 'libat1_vulkan.so')
    path = sdk_root() / 'lib' / suffix
    if not path.is_file():
        raise RuntimeError('Build the Vulkan renderer fixture SDK first: '
                           f'python tools/build_vulkan.py --sdk {sdk_root()}')
    return path.resolve()


def build_linux_fixture(binary, sdk, sources, *, includes=(), flags=(), wraps=(),
                        cxx=None, timeout=90):
    library = (sdk / 'lib/libat1_vulkan.so').resolve(strict=True)
    return NativeProgram(tuple(sources), includes=(*includes, sdk / 'include'),
                         flags=('-O2', *flags, '-pthread'),
                         link=(*('-Wl,--wrap=' + name for name in wraps), library, f'-Wl,-rpath,{library.parent}'),
                         compiler=cxx or os.environ.get('CXX', 'clang++'), compiler_env=None,
                         timeout=timeout).build(binary)


def linux_run_env(runtime, cache, *, drop_prefixes=(), software=False):
    runtime.mkdir(mode=0o700, parents=True, exist_ok=True)
    env = {key: value for key, value in os.environ.items() if not key.startswith(drop_prefixes)}
    env.update(XDG_RUNTIME_DIR=str(runtime), XDG_CACHE_HOME=str(cache))
    if software:
        env['AT1_TEST_SOFTWARE_ADAPTER'] = '1'
    return env
