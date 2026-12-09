"""Build Vulkan effect witnesses with the same production renderer sources."""
import os
from pathlib import Path
import subprocess

from native_renderer_build import ENGINE_SOURCES
from vulkan_fixture import ROOT, build_linux_fixture, linux_run_env

HERE = Path(__file__).resolve().parent
ENGINE = ROOT / 'upstream/runtime/engine'
RUNTIME = ENGINE.parent / 'runtime'


def build_effect(binary, sdk, *sources, flags=('-Wall', '-Wextra', '-Werror'),
                 production=(), includes=(), wraps=(), cxx=None, timeout=90):
    return build_linux_fixture(
        binary, sdk, [*(HERE / source for source in sources), *production,
                      *(ENGINE / source for source in ENGINE_SOURCES)],
        includes=(ENGINE / 'include', *includes), flags=flags, wraps=wraps,
        cxx=cxx, timeout=timeout)


def build_retail_effect(binary, sdk, *sources, defines, includes=(), effect_wave=True,
                        cxx=None, timeout=120):
    production = [ENGINE / 'effect_projection.cpp']
    if effect_wave:
        production += [ENGINE / 'effect_wave.cpp', RUNTIME / 'src/at1_native_effect_assets.cpp']
    return build_effect(
        binary, sdk, *sources, 'effect_test_device.cpp',
        flags=('-O1', '-UNDEBUG', '-ffp-contract=off', *('-D' + name for name in defines)),
        production=production, includes=(RUNTIME / 'include', HERE, binary.parent, *includes),
        wraps=('at1VkDeviceCreateTexture', 'at1VkDeviceCreateBuffer'),
        cxx=os.environ.get('AT1_EFFECT_TRACE_CXX', cxx or 'clang++'), timeout=timeout)


def run_pixel_oracle(binary):
    tmp_path = binary.parent
    result = subprocess.run([binary], timeout=60, capture_output=True, text=True,
                            env=linux_run_env(tmp_path / 'runtime', tmp_path / 'cache'))
    log = result.stdout + result.stderr
    print(log)
    assert result.returncode == 0 and '[at1-vulkan-validation] ERROR:' not in log and 'Validation Error' not in log, log
