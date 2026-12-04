"""Native source lifetimes, palette inheritance and observable decoded pixels."""
import os
from pathlib import Path
import shlex
import subprocess

import pytest

ROOT = Path(__file__).resolve().parents[3]


@pytest.fixture(scope="module")
def native_images(tmp_path_factory):
    binary = tmp_path_factory.mktemp("native-images") / "native-images"
    command = [*shlex.split(os.environ.get("CXX", "c++")), "-std=c++20", "-O2",
               "-Wall", "-Wextra", "-Werror", "-I" + str(ROOT / "upstream/runtime/runtime/src/render/gpu"),
               "-I" + str(ROOT / "upstream/runtime/runtime/include"),
               "-I" + str(ROOT / "native"), "-I" + str(ROOT / "upstream/runtime/engine/vulkan/include"),
               str(Path(__file__).with_name("native_image_resources_cpu.cpp")), "-o", str(binary)]
    if os.environ.get("AT1_UI_SANITIZE") == "1":
        command += ["-fsanitize=address,undefined", "-fno-sanitize-recover=all", "-no-pie"]
    subprocess.run(command, check=True, timeout=60)
    return binary


@pytest.mark.parametrize("case", ["lifetime", "padding", "direct-colors", "palette-inheritance", "indexed-colors", "invalidity",
                                  "direct-upload", "decoder-reuse", "ordered-upload", "decoder-eviction"])
def test_native_image_result(native_images, case):
    result = subprocess.run([native_images, case], capture_output=True, text=True, timeout=30)
    assert result.returncode == 0 and f"PASS {case}" in result.stdout, result.stdout + result.stderr
