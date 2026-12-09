"""RGB surface updates preserve alpha, exact/float depth and immutable sources."""
from pathlib import Path
import subprocess

from vulkan_fixture import ROOT, build_linux_fixture, linux_run_env

RUNTIME = ROOT / 'upstream/runtime/runtime'


def test_native_rgb_surface(tmp_path, linux_vulkan_sdk):
    binary = build_linux_fixture(
        tmp_path / 'native-rgb-surface', linux_vulkan_sdk,
        [Path(__file__).with_name('native_rgb_surface_vulkan.cpp')],
        includes=(RUNTIME / 'src/render/gpu', ROOT / 'native', RUNTIME / 'include',
                  RUNTIME.parent / 'engine/include'),
        flags=('-Wall', '-Wextra', '-Werror'), timeout=60)
    subprocess.run([binary], check=True, timeout=60,
                   env=linux_run_env(tmp_path / 'runtime', tmp_path / 'cache'))
