"""Native surface coverage and per-part HSE alpha against independent pixel oracles."""
from rendering.effects.effect_vulkan_fixture import build_effect, run_pixel_oracle


def test_native_surface_coverage(tmp_path, linux_vulkan_sdk):
    binary = build_effect(
        tmp_path / 'surface-compositor', linux_vulkan_sdk, 'surface_compositor_vulkan.cpp',
        wraps=('at1VkDeviceCreateTexture', 'at1VkTextureGetUsage', 'at1VkEncoderCopyTextureToTexture',
               'at1VkEncoderBeginRenderPass', 'at1VkEncoderBeginColorInputPass'))
    run_pixel_oracle(binary)
