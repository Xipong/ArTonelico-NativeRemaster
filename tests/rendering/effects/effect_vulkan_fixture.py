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


def run_family(tmp_path, sdk, *, plain):
    from rendering.effects.test_effect_recipe import prepare_mode17_retail

    elf = prepare_mode17_retail(tmp_path, plain=plain, family=not plain)
    name = 'plain' if plain else 'wave'
    defines = ('AT1_RECIPE_PLAIN', 'AT1_WAVE_FAMILY_VULKAN', 'AT1_PLAIN_FAMILY_VULKAN') if plain else (
        'AT1_RECIPE_WAVE_FAMILY', 'AT1_WAVE_FAMILY_VULKAN')
    binary = build_retail_effect(
        tmp_path / f'{name}-family-vulkan', sdk, 'effect_recipe_cpu.cpp',
        defines=('AT1_RECIPE_RETAIL', *defines), includes=(ROOT / 'native',))
    env = linux_run_env(tmp_path / 'runtime', tmp_path / 'cache')
    env.pop('AT1_EFFECT_VERTEX_STREAM', None)
    subprocess.run([binary, elf], check=True, timeout=120 if plain else 90, env=env)
