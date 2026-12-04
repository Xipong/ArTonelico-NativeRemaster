"""Native effect geometry residency, with real Vulkan pixels and upload counts."""
import os
from pathlib import Path
import subprocess

import pytest


ROOT = Path(__file__).resolve().parents[3]
ENGINE = ROOT / 'upstream' / 'runtime' / 'engine'


def test_native_effect_vertex_residency(tmp_path):
    sdk_root = os.environ.get('AT1_LINUX_VULKAN_ROOT')
    if not sdk_root:
        pytest.skip('set AT1_LINUX_VULKAN_ROOT to the pinned Vulkan SDK for native Vulkan readback')
    sdk = Path(sdk_root).resolve()
    library = (sdk / 'lib' / 'libat1_vulkan_hal.so').resolve(strict=True)
    binary = tmp_path / 'vertex-reuse'
    runtime = tmp_path / 'runtime'
    runtime.mkdir(mode=0o700)
    subprocess.run([
        os.environ.get('CXX', 'clang++'), '-std=c++20', '-O2', '-UNDEBUG', '-Wall', '-Wextra', '-Werror',
        '-I', ENGINE / 'include', '-I', sdk / 'include',
        ROOT / 'tests/rendering/materials' / 'engine_vertex_reuse_vulkan.cpp', ENGINE / 'vulkan_effect.cpp', ENGINE / 'scene_renderer.cpp',
        ENGINE / 'vulkan_scene.cpp', ENGINE / 'material_pipeline.cpp', ENGINE / 'texture_resource_manager.cpp', ENGINE / 'effect_wave.cpp', ENGINE / 'hse_geometry.cpp',
        library, f'-Wl,-rpath,{library.parent}', '-pthread',
        '-Wl,--wrap=at1HalBufferFlush,--wrap=at1HalDeviceCreateBuffer', '-o', binary,
    ], check=True, timeout=90)
    subprocess.run([binary], check=True, timeout=60,
                   env={**os.environ, 'XDG_RUNTIME_DIR': str(runtime), 'XDG_CACHE_HOME': str(tmp_path / 'cache')})
