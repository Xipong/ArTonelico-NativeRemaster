"""Vulkan renderer lifetime and source-bound mode-5 color/depth readbacks."""
import os
import re
import subprocess

from rendering.effects.effect_vulkan_fixture import (
    ROOT, RUNTIME, build_effect, build_retail_effect, run_pixel_oracle,
)
from vulkan_fixture import linux_run_env


def test_effect_renderer_warmup(tmp_path, linux_vulkan_sdk):
    binary = build_effect(
        tmp_path / 'effect-renderer', linux_vulkan_sdk, 'effect_renderer_vulkan.cpp',
        flags=('-UNDEBUG', '-Wall', '-Wextra', '-Werror'))
    run_pixel_oracle(binary)


def test_mode5_retail_recipe_vulkan(tmp_path, linux_vulkan_sdk):
    """Original AOT author and native HSE/TIM recipe reach real color/depth targets."""
    from rendering.effects.test_effect_recipe import prepare_mode5_retail
    elf = prepare_mode5_retail(tmp_path)
    binary = build_retail_effect(
        tmp_path / 'mode5-retail-vulkan', linux_vulkan_sdk,
        'effect_recipe_cpu.cpp', 'effect_mode5_vulkan.cpp',
        defines=('AT1_RECIPE_RETAIL', 'AT1_RECIPE_MODE5', 'AT1_MODE5_VULKAN'),
        includes=(ROOT / 'native',), cxx=os.environ.get('CXX'), timeout=180)
    env = linux_run_env(tmp_path / 'runtime', tmp_path / 'cache')
    result = subprocess.run([binary, elf], text=True, capture_output=True, timeout=180, env=env)
    print(result.stdout + result.stderr)
    assert result.returncode == 0, result.stdout + result.stderr
    proof = re.search(r'MODE5_VULKAN cases=(\d+) visible=(\d+) rgba_depth_mismatches=0 api_errors=0', result.stdout)
    assert proof and int(proof[1]) > 0 and int(proof[2]) > 0, result.stdout


def test_projected_hse_retail_world_vulkan(tmp_path, linux_vulkan_sdk):
    from rendering.effects.test_effect_projected_hse import prepare_projected_hse_retail
    elf = prepare_projected_hse_retail(tmp_path)
    binary = build_retail_effect(
        tmp_path / 'projected-hse-world', linux_vulkan_sdk,
        'effect_projected_hse_cpu.cpp', 'effect_mode5_vulkan.cpp',
        defines=('AT1_PROJECTED_HSE_VULKAN',), includes=(RUNTIME.parent / 'host',),
        effect_wave=False, cxx=os.environ.get('CXX'), timeout=180)
    env = linux_run_env(tmp_path / 'runtime', tmp_path / 'cache')
    subprocess.run([binary, elf], check=True, timeout=60, env=env)
