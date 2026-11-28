"""Independent fixed-point oracle for the active final PCM mixer."""
from pathlib import Path
import os
import shlex
import shutil
import subprocess


def test_native_stereo_mixer(tmp_path):
    root = Path(__file__).resolve().parents[2]
    compiler = shlex.split(os.environ.get("CXX") or shutil.which("c++") or "")
    assert compiler, "C++20 compiler required"
    exe = tmp_path / "native-stereo-mixer"
    subprocess.run([*compiler, "-std=c++20", "-O2", "-Wall", "-Wextra", "-Werror",
                    "-fsanitize=undefined", "-fno-sanitize-recover=all",
                    "-I" + str(root / "upstream/runtime/runtime/src"),
                    str(root / "tests/audio/native_stereo_mixer.cpp"), "-o", str(exe)],
                   check=True, capture_output=True, text=True, timeout=90)
    result = subprocess.run([str(exe)], capture_output=True, text=True, timeout=30)
    assert result.returncode == 0, result.stdout + result.stderr
    assert "100000 randomized wide sums" in result.stdout
