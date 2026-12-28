"""The production decoder preserves sampled pixels and bounds GPU work across cache pressure."""
import os

import pytest

from native_fixture_build import ROOT, SANITIZERS, SECTIONS, WARNINGS, run_native
from vulkan_fixture import build_linux_fixture, sdk_root

GPU = ROOT / 'upstream/runtime/runtime/src/render/gpu'


@pytest.fixture(scope="module")
def texture_cache(tmp_path_factory):
    sdk = sdk_root()
    if not (sdk / 'lib/libat1_vulkan.so').is_file():
        pytest.skip("requires the native Vulkan fixture SDK")
    sanitizers = SANITIZERS if os.environ.get('AT1_UI_SANITIZE') == '1' else ()
    return build_linux_fixture(
        tmp_path_factory.mktemp('texture-cache') / 'texture-cache', sdk,
        ('tests/rendering/textures/native_texture_cache_vulkan.cpp', GPU / 'at1_hd_textures.cpp'),
        includes=('upstream/runtime/runtime/include', GPU, 'native', 'upstream/runtime/engine/include',
                  'upstream/runtime/core/engine/vulkan/include'),
        flags=('-O1', *WARNINGS, *SECTIONS, '-Wl,--gc-sections', *sanitizers),
        wraps=('at1VkDeviceCreateSampler', 'at1VkDeviceCreateTexture', 'at1VkUploadTexture', 'at1VkUploadRgba8MipChain',
               'at1VkDeviceHasFeature', 'at1VkTextureRelease', 'at1VkUploadTextureFromBuffer'),
        cxx=os.environ.get('CXX', 'g++'), timeout=180,
    )


@pytest.mark.parametrize("case", ["generated-mips", "mips-without-af", "native-leases", "deferred-sampling", "texture-program", "replacement-leases", "retired-storage",
                                 "prepared-frames", "prepared-budget", "prepared-cancellation",
                                 "oversized-native", "oversized-replacement", "alpha-bounds",
                                 "direct-upload", "shared-palette", "decoder-reuse", "decoder-eviction",
                                 "bc-admission", "bc-unavailable", "cancelled-native", "cancelled-recycled",
                                 "cancelled-mips", "cancelled-hd", "cancelled-rgb", "admission-retry"])
def test_native_texture_cache_consumers(texture_cache, case):
    run_native(texture_cache, case, expect=(f'PASS {case}',), timeout=60)
