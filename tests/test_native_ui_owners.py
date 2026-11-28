"""Native text and canvas ownership without guest/source-format dependencies."""
from pathlib import Path
import os
import shlex
import subprocess

ROOT = Path(__file__).resolve().parents[1]


def test_native_ui_owners(tmp_path):
    binary = tmp_path / "native-ui-owners"
    subprocess.run([
        *shlex.split(os.environ.get("CXX", "g++")), "-std=c++20", "-O1", "-g",
        "-Wall", "-Wextra", "-Werror", "-fsanitize=address,undefined",
        "-fno-sanitize-recover=all", "-no-pie", "-I", str(ROOT / "native"),
        str(ROOT / "tests/native_ui_owners_cpu.cpp"), "-o", str(binary),
    ], check=True, timeout=90)
    subprocess.run([str(binary)], check=True, timeout=30,
                   env={**os.environ, "ASAN_OPTIONS": "detect_leaks=0:halt_on_error=1"})


def test_source_ownership():
    assert (ROOT / "native/at1_text_renderer.hpp").read_bytes() == (
        ROOT / "upstream/runtime/runtime/include/at1_text_renderer.hpp").read_bytes()
    assert (ROOT / "native/at1_ui_canvas.hpp").is_file()
    assert not (ROOT / "upstream/runtime/runtime/include/at1_ui_canvas.hpp").exists()
