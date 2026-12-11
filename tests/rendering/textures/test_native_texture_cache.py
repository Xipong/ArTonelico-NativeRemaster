"""The production decoder preserves sampled pixels and bounds GPU work across cache pressure."""
import os
from pathlib import Path
import shlex
import subprocess

import pytest

ROOT = Path(__file__).resolve().parents[3]
GPU = ROOT / "upstream/runtime/runtime/src/render/gpu"


@pytest.fixture(scope="module")
def texture_cache(tmp_path_factory):
    binary = tmp_path_factory.mktemp("texture-cache") / "texture-cache"
    sdk = Path(os.environ.get("AT1_LINUX_VULKAN_ROOT", ROOT/"build/vulkan-sdk"))
    lib = sdk/"lib/libat1_vulkan.so"
    if not lib.is_file():
        pytest.skip("requires the native Vulkan fixture SDK")
    command = [*shlex.split(os.environ.get("CXX", "g++")), "-std=c++20", "-O1",
               "-Wall", "-Wextra", "-Werror", "-ffunction-sections", "-fdata-sections",
               "-Wl,--gc-sections", "-pthread",
               "-I" + str(ROOT / "upstream/runtime/runtime/include"),
               "-I" + str(GPU), "-I" + str(ROOT / "native"),
               "-I" + str(ROOT / "upstream/runtime/engine/include"),
               "-I" + str(ROOT / "upstream/runtime/engine/vulkan/include"),
               str(Path(__file__).with_name("native_texture_cache_vulkan.cpp")),
               str(GPU / "at1_hd_textures.cpp"), str(lib), f"-Wl,-rpath,{lib.parent}",
               "-Wl,--wrap=at1VkDeviceCreateTexture", "-Wl,--wrap=at1VkUploadTexture",
               "-Wl,--wrap=at1VkUploadRgba8MipChain", "-Wl,--wrap=at1VkDeviceHasFeature",
               "-Wl,--wrap=at1VkTextureRelease", "-o", str(binary)]
    command += ["-Wl,--wrap=at1VkUploadTextureFromBuffer"]
    if os.environ.get("AT1_UI_SANITIZE") == "1":
        command += ["-fsanitize=address,undefined", "-fno-sanitize-recover=all", "-no-pie"]
    result = subprocess.run(command, capture_output=True, text=True, timeout=180)
    assert result.returncode == 0, result.stdout + result.stderr
    return binary


@pytest.mark.parametrize("case", ["native-leases", "deferred-sampling", "texture-program", "replacement-leases", "retired-storage",
                                 "prepared-frames", "prepared-budget", "prepared-cancellation",
                                 "oversized-native", "oversized-replacement", "alpha-bounds",
                                 "direct-upload", "shared-palette", "decoder-reuse", "decoder-eviction",
                                 "bc-admission", "bc-unavailable", "cancelled-native", "cancelled-recycled",
                                 "cancelled-mips", "cancelled-hd", "cancelled-rgb", "admission-retry"])
def test_native_texture_cache_consumers(texture_cache, case):
    result = subprocess.run([texture_cache, case], capture_output=True, text=True, timeout=60)
    assert result.returncode == 0 and f"PASS {case}" in result.stdout, result.stdout + result.stderr
