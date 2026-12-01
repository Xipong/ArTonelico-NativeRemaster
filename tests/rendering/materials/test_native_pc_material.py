"""Compiled scene intent preserves opacity, coverage ordering and native depth."""
import os
from pathlib import Path
import shlex
import subprocess

ROOT = Path(__file__).resolve().parents[3]


def test_native_pc_material_pixels(tmp_path):
    binary = tmp_path / "native-pc-material"
    command = [*shlex.split(os.environ.get("CXX", "g++")), "-std=c++20", "-O2",
               "-Wall", "-Wextra", "-Werror",
               "-I" + str(ROOT / "upstream/runtime/runtime/src/render/gpu"),
               str(Path(__file__).with_name("native_pc_material_cpu.cpp")), "-o", str(binary)]
    if os.environ.get("AT1_UI_SANITIZE") == "1":
        command += ["-fsanitize=address,undefined", "-fno-sanitize-recover=all", "-no-pie"]
    subprocess.run(command, check=True, timeout=60)
    result = subprocess.run([binary], text=True, capture_output=True, timeout=30)
    assert result.returncode == 0, result.stdout + result.stderr
    assert result.stdout.count("PASS") == 6
