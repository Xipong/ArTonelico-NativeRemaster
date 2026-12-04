"""SDL input, resize notifications and drawable-only DPI changes."""
from pathlib import Path
import os
import shlex
import subprocess

from sdl_host_build import sdl_flags

ROOT = Path(__file__).resolve().parents[3]


def test_host_display_metrics(tmp_path):
    flags, libraries = sdl_flags()
    executable = tmp_path / "display-metrics"
    subprocess.run([
        *shlex.split(os.environ.get("CXX", "g++")), "-std=c++20", "-O1", "-g",
        "-Wall", "-Wextra", "-Werror", "-fsanitize=address,undefined",
        "-fno-sanitize-recover=all", "-no-pie", "-Wl,--wrap=SDL_GetWindowSizeInPixels", *flags,
        "-I" + str(ROOT / "upstream/runtime/host"),
        "-I" + str(ROOT / "native"),
        "-I" + str(ROOT / "upstream/runtime/runtime/include"),
        Path(__file__).with_name("host_display_metrics.cpp"), str(ROOT / "upstream/runtime/host/keymap.cpp"), *libraries,
        "-o", str(executable),
    ], check=True, timeout=90)
    result = subprocess.run([str(executable)], check=True, text=True, capture_output=True,
                            timeout=30, env={**os.environ, "ASAN_OPTIONS": "detect_leaks=0"})
    assert "host display metrics PASS:" in result.stdout
