"""Visual target leases and the independent installed HSE composition oracle."""

import os
import subprocess
import sys
from pathlib import Path

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
ROOT = Path(__file__).resolve().parents[3]
ENGINE = ROOT / 'upstream/runtime/engine'


def _run_scene_vulkan(tmp_path, assets=()):
    sdk_root = os.environ.get('AT1_LINUX_VULKAN_ROOT')
    if not sdk_root:
        pytest.skip('set AT1_LINUX_VULKAN_ROOT to the pinned Vulkan SDK for native Vulkan readback')
    sdk = Path(sdk_root).resolve()
    library = (sdk / 'lib/libat1_vulkan.so').resolve(strict=True)
    runtime = tmp_path / 'runtime'
    runtime.mkdir(mode=0o700)
    cache = tmp_path / 'cache'
    cache.mkdir()
    binary = tmp_path / 'visual-scene-vulkan'
    runtime_source = ENGINE.parent / 'runtime'
    sources = ('visual_scene', 'vulkan_scene', 'material_pipeline', 'texture_resource_manager',
               'vulkan_effect', 'scene_renderer', 'effect_wave', 'hse_geometry')
    subprocess.run([
        os.environ.get('CXX', 'clang++'), '-std=c++20', '-O2', '-Wall', '-Wextra', '-Werror',
        '-I', ENGINE / 'include', '-I', sdk / 'include', '-I', runtime_source / 'include', '-I', runtime_source / 'src/render/gpu',
        ROOT / 'tests/rendering/presentation/visual_scene_vulkan.cpp',
        *(ENGINE / f'{source}.cpp' for source in sources), runtime_source / 'src/os.cpp', library,
        f'-Wl,-rpath,{library.parent}', '-pthread', '-o', binary,
    ], check=True, timeout=120)
    subprocess.run([binary, *assets], check=True, timeout=120, cwd=tmp_path,
                   env={**os.environ, 'XDG_RUNTIME_DIR': str(runtime), 'XDG_CACHE_HOME': str(cache)})


def test_visual_target_leases_vulkan(tmp_path):
    _run_scene_vulkan(tmp_path)


def test_visual_scene_retail_hse_vulkan(tmp_path):
    from rendering.effects.test_effect_hse_source import extract_hse_effect_sources
    _run_scene_vulkan(tmp_path, extract_hse_effect_sources(tmp_path))
