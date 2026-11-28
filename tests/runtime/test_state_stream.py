"""Production save-state container decoding and unchanged wire format."""
import os
from pathlib import Path
import shlex
import subprocess

ROOT = Path(__file__).resolve().parents[2]


def test_state_stream(tmp_path):
    binary = tmp_path / "state-stream"
    subprocess.run([
        *shlex.split(os.environ.get("CXX", "g++")), "-std=c++20", "-O1",
        "-Wall", "-Wextra", "-Werror", "-fsanitize=undefined",
        "-fno-sanitize-recover=all", "-I" + str(ROOT / "upstream/runtime/runtime/include"),
        str(ROOT / "tests/runtime/state_stream_cpu.cpp"), "-o", str(binary),
    ], check=True, timeout=90)
    subprocess.run([str(binary)], check=True, timeout=30)
