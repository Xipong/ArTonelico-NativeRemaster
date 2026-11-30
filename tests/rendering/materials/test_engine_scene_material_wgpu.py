"""Offscreen Vulkan readback of the production Painter's material policy."""
import os
from pathlib import Path
import subprocess

import pytest  # pyright: ignore[reportMissingImports]

ROOT = Path(__file__).resolve().parents[3]
ENGINE = ROOT / 'upstream' / 'runtime' / 'engine'


@pytest.mark.parametrize('fixture', ['engine_scene_material_wgpu', 'rgb24_scene_publication_wgpu'])
def test_engine_scene_material_wgpu(tmp_path, fixture):
    sdk_root = os.environ.get('AT1_LINUX_WGPU_ROOT')
    if not sdk_root:
        return pytest.skip('set AT1_LINUX_WGPU_ROOT to the pinned WGPU SDK for native Vulkan readback')
    sdk = Path(sdk_root).resolve()
    library = (sdk / 'lib' / 'libat1_wgpu_hal.so').resolve(strict=True)
    runtime = tmp_path / 'runtime'
    runtime.mkdir(mode=0o700)
    cache = tmp_path / 'cache'
    cache.mkdir()
    binary = tmp_path / 'scene-material-wgpu'
    subprocess.run([
        os.environ.get('CXX', 'clang++'), '-std=c++20', '-O2', '-Wall', '-Wextra', '-Werror',
        '-I', ENGINE / 'include', '-I', sdk / 'include',
        *(['-DAT1_COUNT_NATIVE_DRAWS','-Wl,--wrap=wgpuRenderPassEncoderDraw'] if fixture=='engine_scene_material_wgpu' else []),
        ROOT / 'tests' / f'{fixture}.cpp', ENGINE / 'wgpu_scene.cpp', ENGINE / 'material_pipeline.cpp', ENGINE / 'texture_resource_manager.cpp',
        library, f'-Wl,-rpath,{library.parent}', '-pthread', '-o', binary,
    ], check=True, timeout=90)
    subprocess.run([binary], check=True, timeout=60,
                   env={**os.environ, 'XDG_RUNTIME_DIR': str(runtime), 'XDG_CACHE_HOME': str(cache)})
