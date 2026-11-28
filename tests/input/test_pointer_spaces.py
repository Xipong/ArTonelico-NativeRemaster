"""Production pointer-space transport, independent of SDL and game data."""
from pathlib import Path
import os
import shlex
import subprocess

ROOT = Path(__file__).resolve().parents[2]


def test_pointer_spaces(tmp_path):
    executable = tmp_path / "pointer-spaces"
    subprocess.run([
        *shlex.split(os.environ.get("CXX", "g++")), "-std=c++20", "-O1", "-g",
        "-Wall", "-Wextra", "-Werror", "-fsanitize=address,undefined",
        "-fno-sanitize-recover=all", "-no-pie",
        "-I" + str(ROOT / "upstream/runtime/host"),
        "-I" + str(ROOT / "native"),
        "-I" + str(ROOT / "upstream/runtime/runtime/include"),
        str(ROOT / "tests/input/pointer_spaces_cpu.cpp"), "-o", str(executable),
    ], check=True, timeout=60)
    result = subprocess.run([str(executable)], check=True, text=True, capture_output=True,
                            timeout=30, env={**os.environ, "ASAN_OPTIONS": "detect_leaks=0"})
    assert "pointer spaces PASS:" in result.stdout
