"""Exercise the shared admission executor without proprietary game assets."""
import os
from pathlib import Path
import shlex
import shutil
import subprocess

import pytest

ROOT = Path(__file__).resolve().parents[2]


def test_ordered_parallel_admission(tmp_path):
    compiler = os.environ.get("CXX") or shutil.which("g++") or shutil.which("clang++")
    if not compiler:
        pytest.skip("C++20 compiler unavailable")
    exe = tmp_path / "ordered-admission"
    subprocess.run([*shlex.split(compiler), "-std=c++20", "-O2", "-Wall", "-Wextra",
                    "-Werror", "-pthread", "-I", ROOT / "native",
                    ROOT / "tests/resources/ordered_admission_cpu.cpp", "-o", exe],
                   check=True, timeout=60)
    subprocess.run([exe], check=True, timeout=15)
