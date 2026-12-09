"""Real retail wave-family dispatch to native recipe and Vulkan readback."""
import subprocess

from rendering.effects.effect_vulkan_fixture import ROOT, build_retail_effect
from rendering.effects.test_effect_recipe import prepare_mode17_retail
from vulkan_fixture import linux_run_env


def test_wave_family_retail_vulkan(tmp_path, linux_vulkan_sdk):
    elf = prepare_mode17_retail(tmp_path, family=True)
    binary = build_retail_effect(
        tmp_path / 'wave-family-vulkan', linux_vulkan_sdk,
        'effect_recipe_cpu.cpp', 'effect_wave_family_vulkan.cpp',
        defines=('AT1_RECIPE_RETAIL', 'AT1_RECIPE_WAVE_FAMILY', 'AT1_WAVE_FAMILY_VULKAN'),
        includes=(ROOT / 'native',))
    env = linux_run_env(tmp_path / 'runtime', tmp_path / 'cache')
    env.pop('AT1_EFFECT_VERTEX_STREAM', None)
    subprocess.run([binary, elf], check=True, timeout=90, env=env)
