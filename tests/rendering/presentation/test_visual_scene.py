"""Visual target leases and the independent installed HSE composition oracle."""
from pathlib import Path
import subprocess

from native_renderer_build import ENGINE_SOURCES
from vulkan_fixture import ROOT, build_linux_fixture, linux_run_env

ENGINE = ROOT / 'upstream/runtime/engine'


def _run_scene_vulkan(tmp_path, sdk, assets=()):
    runtime = ENGINE.parent / 'runtime'
    binary = build_linux_fixture(
        tmp_path / 'visual-scene-vulkan', sdk,
        [Path(__file__).with_name('visual_scene_vulkan.cpp'), ENGINE / 'visual_scene.cpp',
         ENGINE / 'effect_wave.cpp', *(ENGINE / source for source in ENGINE_SOURCES), runtime / 'src/os.cpp'],
        includes=(ENGINE / 'include', runtime / 'include', runtime / 'src/render/gpu'),
        flags=('-Wall', '-Wextra', '-Werror'), timeout=120)
    subprocess.run([binary, *assets], check=True, timeout=120, cwd=tmp_path,
                   env=linux_run_env(tmp_path / 'runtime', tmp_path / 'cache'))


def test_visual_target_leases_vulkan(tmp_path, linux_vulkan_sdk):
    _run_scene_vulkan(tmp_path, linux_vulkan_sdk)


def test_visual_scene_retail_hse_vulkan(tmp_path, linux_vulkan_sdk):
    from rendering.effects.test_effect_hse_source import extract_hse_effect_sources
    _run_scene_vulkan(tmp_path, linux_vulkan_sdk, extract_hse_effect_sources(tmp_path))
