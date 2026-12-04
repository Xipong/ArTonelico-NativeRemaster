"""The production decoder preserves resident identities across cache pressure."""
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
    command = [*shlex.split(os.environ.get("CXX", "g++")), "-std=c++20", "-O1",
               "-Wall", "-Wextra", "-Werror", "-ffunction-sections", "-fdata-sections",
               "-Wl,--gc-sections", "-pthread",
               "-I" + str(ROOT / "upstream/runtime/runtime/include"),
               "-I" + str(GPU), "-I" + str(ROOT / "native"),
               "-I" + str(ROOT / "upstream/runtime/engine/vulkan/include"),
               str(Path(__file__).with_name("native_texture_cache_cpu.cpp")),
               str(GPU / "at1_hd_textures.cpp"), "-o", str(binary)]
    if os.environ.get("AT1_UI_SANITIZE") == "1":
        command += ["-fsanitize=address,undefined", "-fno-sanitize-recover=all", "-no-pie"]
    result = subprocess.run(command, capture_output=True, text=True, timeout=180)
    assert result.returncode == 0, result.stdout + result.stderr
    return binary


@pytest.mark.parametrize("case", ["native-leases", "replacement-leases",
                                 "oversized-native", "oversized-replacement", "alpha-bounds"])
def test_native_texture_cache_consumers(texture_cache, case):
    result = subprocess.run([texture_cache, case], capture_output=True, text=True, timeout=60)
    assert result.returncode == 0 and f"PASS {case}" in result.stdout, result.stdout + result.stderr
