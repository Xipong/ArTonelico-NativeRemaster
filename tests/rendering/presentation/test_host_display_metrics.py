"""Actual State and window resize callback with controlled drawable-only DPI."""
from pathlib import Path
import os
import shlex
import shutil
import subprocess

import pytest

ROOT = Path(__file__).resolve().parents[3]


def test_host_display_metrics(tmp_path):
    if os.environ.get("SDL2_INCLUDE_DIR"):
        flags = ["-I" + os.environ["SDL2_INCLUDE_DIR"]]
        libraries = [os.environ.get("SDL2_LIBRARY", "-lSDL2")]
    elif shutil.which("sdl2-config"):
        flags = shlex.split(subprocess.check_output(["sdl2-config", "--cflags"], text=True))
        libraries = shlex.split(subprocess.check_output(["sdl2-config", "--libs"], text=True))
    else:
        pytest.skip("SDL2 development headers unavailable")
    window = (ROOT / "upstream/runtime/host/window.cpp").read_text()
    start = window.index("    g_desktop.set_resize_sink(")
    end = window.index("    });", start) + len("    });")
    callback = window[start:end].replace("g_desktop", "state")
    fixture = (ROOT / "tests/rendering/presentation/host_display_metrics.cpp").read_text()
    source = tmp_path / "display-metrics.cpp"
    source.write_text(fixture.replace("/*RESIZE_WIRING*/", callback))
    executable = tmp_path / "display-metrics"
    subprocess.run([
        *shlex.split(os.environ.get("CXX", "g++")), "-std=c++20", "-O1", "-g",
        "-Wall", "-Wextra", "-Werror", "-fsanitize=address,undefined",
        "-fno-sanitize-recover=all", "-no-pie", *flags,
        "-I" + str(ROOT / "upstream/runtime/host"),
        "-I" + str(ROOT / "native"),
        "-I" + str(ROOT / "upstream/runtime/runtime/include"),
        str(source), str(ROOT / "upstream/runtime/host/keymap.cpp"), *libraries,
        "-o", str(executable),
    ], check=True, timeout=90)
    result = subprocess.run([str(executable)], check=True, text=True, capture_output=True,
                            timeout=30, env={**os.environ, "ASAN_OPTIONS": "detect_leaks=0"})
    assert "host display metrics PASS:" in result.stdout
