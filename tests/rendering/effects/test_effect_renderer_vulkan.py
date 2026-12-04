"""Vulkan renderer lifetime and source-bound mode-5 color/depth readbacks."""
import os
from pathlib import Path
import re
import subprocess

import pytest  # pyright: ignore[reportMissingImports]

ROOT = Path(__file__).resolve().parents[3]
ENGINE = ROOT / 'upstream' / 'runtime' / 'engine'


def test_effect_renderer_warmup(tmp_path):
    sdk_root = os.environ.get('AT1_LINUX_VULKAN_ROOT')
    if not sdk_root:
        pytest.skip('set AT1_LINUX_VULKAN_ROOT to the HAL SDK for Vulkan readback')
    sdk = Path(sdk_root).resolve()
    library = (sdk / 'lib' / 'libat1_vulkan_hal.so').resolve(strict=True)
    binary = tmp_path / 'effect-renderer'
    subprocess.run([
        os.environ.get('CXX', 'clang++'), '-std=c++20', '-O2', '-UNDEBUG', '-Wall', '-Wextra', '-Werror',
        '-I', ENGINE / 'include', '-I', sdk / 'include', ROOT / 'tests/rendering/effects' / 'effect_renderer_vulkan.cpp',
        *(ENGINE / name for name in ('vulkan_effect.cpp', 'scene_renderer.cpp', 'vulkan_scene.cpp', 'material_pipeline.cpp', 'texture_resource_manager.cpp', 'hse_geometry.cpp')),
        *(f'-Wl,--wrap=at1Hal{name}' for name in (
            'DeviceCreateRenderPipeline', 'DeviceCreateTexture', 'TextureCreateView', 'UploadTexture',
            'EncoderBeginRenderPass', 'DeviceCreateBuffer', 'UploadBuffer', 'RenderPassSetVertexBuffer',
            'DeviceCreateDescriptorSet', 'DeviceGetLimits', 'BufferGetSize',
        )),
        f'-Wl,-rpath,{library.parent}', library, '-pthread', '-o', binary,
    ], check=True, timeout=90)
    runtime = tmp_path / 'runtime'
    runtime.mkdir(mode=0o700)
    env = {**os.environ, 'XDG_RUNTIME_DIR': str(runtime), 'XDG_CACHE_HOME': str(tmp_path / 'cache')}
    result = subprocess.run([binary], timeout=60, env=env, capture_output=True, text=True)
    log = result.stdout + result.stderr
    print(log)
    assert result.returncode == 0 and '[at1-vulkan-validation] ERROR:' not in log and 'Validation Error' not in log, log


def test_mode5_retail_recipe_vulkan(tmp_path):
    """Original AOT author and native HSE/TIM recipe reach real color/depth targets."""
    sdk_root = os.environ.get('AT1_LINUX_VULKAN_ROOT')
    if not sdk_root:
        pytest.skip('set AT1_LINUX_VULKAN_ROOT for the retail mode-5 Vulkan comparison')
    from rendering.effects.test_effect_recipe import prepare_mode5_retail
    elf = prepare_mode5_retail(tmp_path)
    sdk = Path(sdk_root).resolve()
    library = (sdk / 'lib' / 'libat1_vulkan_hal.so').resolve(strict=True)
    binary = tmp_path / 'mode5-retail-vulkan'
    subprocess.run([
        os.environ.get('AT1_EFFECT_TRACE_CXX', os.environ.get('CXX', 'clang++')),
        '-std=c++20', '-O1', '-UNDEBUG', '-ffp-contract=off',
        '-DAT1_RECIPE_RETAIL', '-DAT1_RECIPE_MODE5', '-DAT1_MODE5_VULKAN',
        '-I', ENGINE / 'include', '-I', ENGINE.parent / 'runtime/include', '-I', ROOT / 'native',
        '-I', ROOT / 'tests/rendering/effects', '-I', tmp_path, '-I', sdk / 'include',
        ROOT / 'tests/rendering/effects/effect_recipe_cpu.cpp', ROOT / 'tests/rendering/effects/effect_mode5_vulkan.cpp',
        ENGINE.parent / 'runtime/src/at1_native_effect_assets.cpp',
        *(ENGINE / name for name in ('effect_projection.cpp', 'effect_wave.cpp',
                                     'vulkan_effect.cpp', 'scene_renderer.cpp', 'vulkan_scene.cpp', 'material_pipeline.cpp', 'texture_resource_manager.cpp', 'hse_geometry.cpp')),
        '-Wl,--wrap=at1HalDeviceCreateTexture', '-Wl,--wrap=at1HalDeviceCreateBuffer',
        f'-Wl,-rpath,{library.parent}', library, '-pthread', '-o', binary,
    ], check=True, timeout=180)
    runtime = tmp_path / 'runtime'
    runtime.mkdir(mode=0o700)
    env = {**os.environ, 'XDG_RUNTIME_DIR': str(runtime), 'XDG_CACHE_HOME': str(tmp_path / 'cache')}
    result = subprocess.run([binary, elf], text=True, capture_output=True, timeout=180, env=env)
    print(result.stdout + result.stderr)
    assert result.returncode == 0, result.stdout + result.stderr
    proof = re.search(r'MODE5_VULKAN cases=(\d+) visible=(\d+) rgba_depth_mismatches=0 api_errors=0', result.stdout)
    assert proof and int(proof[1]) > 0 and int(proof[2]) > 0, result.stdout


def test_projected_hse_retail_world_vulkan(tmp_path):
    sdk_root = os.environ.get('AT1_LINUX_VULKAN_ROOT')
    if not sdk_root:
        pytest.skip('set AT1_LINUX_VULKAN_ROOT for the retail projected HSE comparison')
    from rendering.effects.test_effect_projected_hse import prepare_projected_hse_retail
    elf = prepare_projected_hse_retail(tmp_path)
    sdk = Path(sdk_root).resolve()
    library = (sdk / 'lib' / 'libat1_vulkan_hal.so').resolve(strict=True)
    binary = tmp_path / 'projected-hse-world'
    subprocess.run([
        os.environ.get('AT1_EFFECT_TRACE_CXX', os.environ.get('CXX', 'clang++')),
        '-std=c++20', '-O1', '-UNDEBUG', '-ffp-contract=off', '-DAT1_PROJECTED_HSE_VULKAN',
        '-I', ENGINE / 'include', '-I', ENGINE.parent / 'runtime/include', '-I', ENGINE.parent / 'host',
        '-I', tmp_path, '-I', sdk / 'include',
        ROOT / 'tests/rendering/effects/effect_projected_hse_cpu.cpp',
        ROOT / 'tests/rendering/effects/effect_mode5_vulkan.cpp',
        *(ENGINE / name for name in ('effect_projection.cpp', 'vulkan_effect.cpp', 'scene_renderer.cpp',
                                     'vulkan_scene.cpp', 'material_pipeline.cpp', 'texture_resource_manager.cpp', 'hse_geometry.cpp')),
        '-Wl,--wrap=at1HalDeviceCreateTexture', '-Wl,--wrap=at1HalDeviceCreateBuffer',
        f'-Wl,-rpath,{library.parent}', library, '-pthread', '-o', binary,
    ], check=True, timeout=180)
    runtime = tmp_path / 'runtime'
    runtime.mkdir(mode=0o700)
    env = {**os.environ, 'XDG_RUNTIME_DIR': str(runtime), 'XDG_CACHE_HOME': str(tmp_path / 'cache')}
    subprocess.run([binary, elf], check=True, timeout=60, env=env)
