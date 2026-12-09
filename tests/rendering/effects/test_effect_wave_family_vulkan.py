"""Real retail wave-family dispatch -> native recipe -> Vulkan readback."""
import os
from pathlib import Path
import subprocess

import pytest

from rendering.effects.test_effect_recipe import ENGINE, ROOT, RUNTIME, prepare_mode17_retail


def test_wave_family_retail_vulkan(tmp_path):
    sdk_root = os.environ.get('AT1_LINUX_VULKAN_ROOT')
    if not sdk_root:
        pytest.skip('requires pinned Linux Vulkan SDK and Vulkan adapter')
    elf = prepare_mode17_retail(tmp_path, family=True)
    sdk = Path(sdk_root).resolve()
    library = (sdk/'lib/libat1_vulkan.so').resolve(strict=True)
    binary = tmp_path/'wave-family-vulkan'
    subprocess.run([
        os.environ.get('AT1_EFFECT_TRACE_CXX', 'clang++'), '-std=c++20', '-O1', '-UNDEBUG',
        '-ffp-contract=off', '-DAT1_RECIPE_RETAIL', '-DAT1_RECIPE_WAVE_FAMILY', '-DAT1_WAVE_FAMILY_VULKAN',
        '-I', ENGINE/'include', '-I', RUNTIME, '-I', ROOT/'native', '-I', ROOT/'tests/rendering/effects', '-I', tmp_path,
        '-I', sdk/'include', ROOT/'tests/rendering/effects/effect_recipe_cpu.cpp',
        ROOT/'tests/rendering/effects/effect_wave_family_vulkan.cpp',
        ROOT / 'tests/rendering/effects/effect_test_device.cpp',
        *(ENGINE/name for name in ('effect_projection.cpp', 'effect_wave.cpp',
                                  'vulkan_effect.cpp', 'scene_renderer.cpp', 'vulkan_scene.cpp', 'material_pipeline.cpp', 'texture_resource_manager.cpp', 'hse_geometry.cpp')),
        ROOT/'upstream/runtime/runtime/src/at1_native_effect_assets.cpp',
        '-Wl,--wrap=at1VkDeviceCreateTexture', '-Wl,--wrap=at1VkDeviceCreateBuffer',
        f'-Wl,-rpath,{library.parent}', library, '-pthread', '-o', binary,
    ], check=True, timeout=120)
    runtime = tmp_path/'runtime'
    runtime.mkdir(mode=0o700)
    env = {**os.environ, 'XDG_RUNTIME_DIR': str(runtime),
           'XDG_CACHE_HOME': str(tmp_path/'cache')}
    env.pop('AT1_EFFECT_VERTEX_STREAM', None)
    subprocess.run([binary, elf], check=True, timeout=90, env=env)
