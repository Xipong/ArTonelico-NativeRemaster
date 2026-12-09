"""Native effect geometry and material lifetimes across Vulkan readbacks."""
from pathlib import Path
import subprocess

from native_renderer_build import ENGINE_SOURCES
from vulkan_fixture import ROOT, build_linux_fixture, linux_run_env

ENGINE = ROOT / 'upstream/runtime/engine'


def test_native_effect_vertex_residency(tmp_path, linux_vulkan_sdk):
    binary = build_linux_fixture(
        tmp_path / 'vertex-reuse', linux_vulkan_sdk,
        [Path(__file__).with_name('engine_vertex_reuse_vulkan.cpp'), ENGINE / 'effect_wave.cpp',
         *(ENGINE / source for source in ENGINE_SOURCES)],
        includes=(ENGINE / 'include',), flags=('-UNDEBUG', '-Wall', '-Wextra', '-Werror'),
        wraps=('at1VkBufferFlush', 'at1VkDeviceCreateBuffer'))
    subprocess.run([binary], check=True, timeout=60,
                   env=linux_run_env(tmp_path / 'runtime', tmp_path / 'cache'))
