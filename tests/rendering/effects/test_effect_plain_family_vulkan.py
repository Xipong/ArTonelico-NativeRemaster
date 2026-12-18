"""Retail direct/layered source to native graph and Vulkan color/depth readback."""
from rendering.effects.effect_vulkan_fixture import run_family


def test_plain_family_retail_vulkan(tmp_path, linux_vulkan_sdk):
    run_family(tmp_path, linux_vulkan_sdk, plain=True)
