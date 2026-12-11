"""Real renderer admission, retained effect sampling, pixels and reuse."""
from pathlib import Path
from native_renderer_build import build_painter
from native_fixture_build import run_native
from vulkan_fixture import HEADERS, library_path, linux_run_env

def test_native_effect_geometry_vulkan(tmp_path):
    binary = build_painter(tmp_path / 'effect-geometry', Path(__file__).with_name('native_effect_geometry_vulkan.cpp'),
                           library_path(), HEADERS, flags=('-O1', '-UNDEBUG', '-DAT1_NATIVE_VULKAN_WITH_RENDERER'))
    run_native(binary, environment=linux_run_env(tmp_path / 'runtime', tmp_path / 'cache', software=True),
               expect=('PASS effect GPU:',), timeout=120)
