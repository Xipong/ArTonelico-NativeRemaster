"""Native surface coverage and per-part HSE alpha against independent pixel oracles."""
import os
from pathlib import Path
import subprocess

import pytest

ROOT = Path(__file__).resolve().parents[3]
ENGINE = ROOT / 'upstream/runtime/engine'


def test_native_surface_coverage(tmp_path):
    sdk_root = os.environ.get('AT1_LINUX_VULKAN_ROOT')
    if not sdk_root:
        pytest.skip('set AT1_LINUX_VULKAN_ROOT for the native surface Vulkan witness')
    sdk = Path(sdk_root).resolve()
    library = (sdk / 'lib/libat1_vulkan.so').resolve(strict=True)
    binary = tmp_path / 'surface-compositor'
    subprocess.run([
        os.environ.get('CXX', 'clang++'), '-std=c++20', '-O2', '-Wall', '-Wextra', '-Werror',
        '-I', ENGINE / 'include', '-I', sdk / 'include', ROOT / 'tests/rendering/effects/surface_compositor_vulkan.cpp',
        *(ENGINE / name for name in ('vulkan_effect.cpp', 'vulkan_scene.cpp', 'hse_geometry.cpp', 'material_pipeline.cpp',
                                  'texture_resource_manager.cpp', 'scene_renderer.cpp')),
        '-Wl,--wrap=at1VkDeviceCreateTexture,--wrap=at1VkTextureGetUsage',
        '-Wl,--wrap=at1VkEncoderCopyTextureToTexture,--wrap=at1VkEncoderBeginRenderPass',
        '-Wl,--wrap=at1VkEncoderBeginColorInputPass', f'-Wl,-rpath,{library.parent}', library,
        '-pthread', '-o', binary,
    ], check=True, timeout=90)
    runtime = tmp_path / 'runtime'
    runtime.mkdir(mode=0o700)
    env = {**os.environ, 'XDG_RUNTIME_DIR': str(runtime), 'XDG_CACHE_HOME': str(tmp_path / 'cache')}
    result = subprocess.run([binary], timeout=60, env=env, capture_output=True, text=True)
    log = result.stdout + result.stderr
    print(log)
    assert result.returncode == 0 and '[at1-vulkan-validation] ERROR:' not in log and 'Validation Error' not in log, log
