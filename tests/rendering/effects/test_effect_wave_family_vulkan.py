"""Real retail wave-family dispatch to native recipe and Vulkan readback."""
from rendering.effects.effect_vulkan_fixture import run_family


def test_wave_family_retail_vulkan(tmp_path, linux_vulkan_sdk):
    run_family(tmp_path, linux_vulkan_sdk, plain=False)
