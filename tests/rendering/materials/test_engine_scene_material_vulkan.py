"""Offscreen Vulkan readback of the production Painter's material policy."""
import os
from pathlib import Path
import subprocess

import pytest  # pyright: ignore[reportMissingImports]

ROOT = Path(__file__).resolve().parents[3]
ENGINE = ROOT / 'upstream' / 'runtime' / 'engine'


def test_engine_scene_material_vulkan(tmp_path):
    sdk_root = os.environ.get('AT1_LINUX_VULKAN_ROOT')
    if not sdk_root:
        return pytest.skip('set AT1_LINUX_VULKAN_ROOT to the pinned Vulkan SDK for native Vulkan readback')
    sdk = Path(sdk_root).resolve()
    library = (sdk / 'lib' / 'libat1_vulkan_hal.so').resolve(strict=True)
    runtime = tmp_path / 'runtime'
    runtime.mkdir(mode=0o700)
    cache = tmp_path / 'cache'
    cache.mkdir()
    binary = tmp_path / 'scene-material-vulkan'
    subprocess.run([
        os.environ.get('CXX', 'clang++'), '-std=c++20', '-O2', '-Wall', '-Wextra', '-Werror',
        '-I', ENGINE / 'include', '-I', sdk / 'include',
        '-DAT1_COUNT_NATIVE_DRAWS','-Wl,--wrap=at1HalRenderPassDraw',
        ROOT / 'tests' / 'engine_scene_material_vulkan.cpp', ENGINE / 'vulkan_scene.cpp', ENGINE / 'material_pipeline.cpp', ENGINE / 'texture_resource_manager.cpp',
        library, f'-Wl,-rpath,{library.parent}', '-pthread', '-o', binary,
    ], check=True, timeout=90)
    subprocess.run([binary], check=True, timeout=60,
                   env={**os.environ, 'XDG_RUNTIME_DIR': str(runtime), 'XDG_CACHE_HOME': str(cache)})
