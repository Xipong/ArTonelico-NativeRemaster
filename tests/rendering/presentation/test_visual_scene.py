"""Visual target leases and the independent installed HSE composition oracle."""
from functools import cache
from pathlib import Path
import subprocess

import pytest

from native_renderer_sources import engine_sources
from native_fixture_build import runtime_core
from vulkan_fixture import ROOT, build_linux_fixture, linux_run_env

ENGINE = ROOT / 'upstream/runtime/engine'


@pytest.fixture(scope='module')
def scene_binary(tmp_path_factory):
    # SDK selection is per test. Only the executable can be shared.
    @cache
    def build(sdk):
        runtime = ENGINE.parent / 'runtime'
        return build_linux_fixture(
            tmp_path_factory.mktemp('visual-scene') / 'visual-scene-vulkan', sdk,
            [Path(__file__).with_name('visual_scene_vulkan.cpp'), runtime_core() / 'engine/visual_scene.cpp',
             ENGINE.parent / 'core/engine/effect_wave.cpp', *engine_sources(), runtime_core() / 'runtime/src/os.cpp'],
            includes=(ENGINE / 'include', runtime / 'include', runtime / 'src/render/gpu'),
            flags=('-Wall', '-Wextra', '-Werror'), timeout=120)
    return build


def _run_scene_vulkan(tmp_path, binary, assets=()):
    subprocess.run([binary, *assets], check=True, timeout=120, cwd=tmp_path,
                   env=linux_run_env(tmp_path / 'runtime', tmp_path / 'cache'))


def test_visual_target_leases_vulkan(tmp_path, linux_vulkan_sdk, scene_binary):
    _run_scene_vulkan(tmp_path, scene_binary(linux_vulkan_sdk))


def test_visual_scene_retail_hse_vulkan(tmp_path, linux_vulkan_sdk, scene_binary):
    from rendering.effects.test_effect_hse_source import extract_hse_effect_sources
    assets = extract_hse_effect_sources(tmp_path)
    _run_scene_vulkan(tmp_path, scene_binary(linux_vulkan_sdk), assets)
