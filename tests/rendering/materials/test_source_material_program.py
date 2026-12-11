"""The retained material compiler preserves the preexisting source operand ABI."""
import os
from pathlib import Path
import shlex
import subprocess

import pytest

ROOT = Path(__file__).resolve().parents[3]


@pytest.fixture(scope="module")
def material_program(tmp_path_factory):
    binary = tmp_path_factory.mktemp("material-program") / "material-program"
    command = [*shlex.split(os.environ.get("CXX", "g++")), "-std=c++20", "-O2",
               "-Wall", "-Wextra", "-Werror", "-pthread",
               "-I" + str(ROOT / "upstream/runtime/runtime/include"),
               "-I" + str(ROOT / "upstream/runtime/runtime/src"),
               "-I" + str(ROOT / "upstream/runtime/runtime/src/render/gpu"),
               "-I" + str(ROOT / "native"),
               str(Path(__file__).with_name("source_material_program_cpu.cpp")), "-o", str(binary)]
    if os.environ.get("AT1_UI_SANITIZE") == "1":
        command += ["-fsanitize=address,undefined", "-fno-sanitize-recover=all", "-no-pie"]
    result = subprocess.run(command, capture_output=True, text=True, timeout=180)
    assert result.returncode == 0, result.stdout + result.stderr
    return binary


@pytest.mark.parametrize("case", ["operands", "mip-edges", "identity"])
def test_source_material_program(material_program, case):
    result = subprocess.run([material_program, case], capture_output=True, text=True, timeout=60)
    assert result.returncode == 0 and f"PASS {case}" in result.stdout, result.stdout + result.stderr
