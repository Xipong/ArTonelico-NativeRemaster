"""Offscreen Vulkan readback of the production Painter's material policy."""
import subprocess
import sys

from native_fixture_build import runtime_core
from vulkan_fixture import ROOT, build_linux_fixture, linux_run_env

ENGINE = runtime_core() / 'engine'


def test_engine_scene_material_vulkan(tmp_path, linux_vulkan_sdk):
    binary = build_linux_fixture(
        tmp_path / 'scene-material-vulkan', linux_vulkan_sdk,
        [ROOT / 'tests/engine_scene_material_vulkan.cpp', ENGINE / 'vulkan_scene.cpp',
         ENGINE / 'material_pipeline.cpp', ENGINE / 'texture_resource_manager.cpp'],
        includes=(ENGINE / 'include',), flags=('-Wall', '-Wextra', '-Werror'))
    subprocess.run([binary], check=True, timeout=60,
                   env=linux_run_env(tmp_path / 'runtime', tmp_path / 'cache'))


def test_replacement_atlas_edges(tmp_path, linux_vulkan_sdk):
    env = linux_run_env(tmp_path / 'runtime', tmp_path / 'cache', software=True)
    env['AT1_LINUX_VULKAN_ROOT'] = str(linux_vulkan_sdk)
    subprocess.run([sys.executable, '-B', ROOT / 'tests/run_texture_style_vulkan.py',
                    '--backend', 'vulkan-cpu', '--work-dir', tmp_path / 'styles'],
                   env=env, check=True, timeout=260)
