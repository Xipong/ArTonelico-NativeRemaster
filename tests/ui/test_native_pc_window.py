"""System PC-page composition and input in the original game scene."""
from pathlib import Path
import os
import sys
import shlex
import subprocess
import tempfile
import unittest


sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from native_input_link_profiles import PC_MOUSE_LINK_MODULES
from sdl_host_build import sdl_flags

ROOT = Path(__file__).resolve().parents[2]


class NativePcWindow(unittest.TestCase):
    def test_source_scene_coordinator_and_deferred_ack(self):
        with tempfile.TemporaryDirectory() as directory:
            binary = Path(directory) / "native-pc-window-coordinator"
            sdl = []
            if os.environ.get("AT1_PC_WINDOW_SDL") == "1":
                flags, libs = sdl_flags()
                sdl = ["-DAT1_PC_WINDOW_SDL", *flags, ROOT / "upstream/runtime/host/keymap.cpp", *libs]
            subprocess.run([
                *shlex.split(os.environ.get("CXX", "g++")), "-std=c++20", "-O1", "-g",
                "-Wall", "-Wextra", "-Werror", "-Wno-misleading-indentation", "-Wno-error=deprecated-declarations",
                "-ffunction-sections", "-fdata-sections", "-Wl,--gc-sections",
                "-fsanitize=address,undefined", "-fno-sanitize-recover=all", "-no-pie", "-pthread",
                "-I" + str(ROOT / "native"), "-I" + str(ROOT / "upstream/runtime/runtime/include"),
                "-I" + str(ROOT / "upstream/runtime/host"),
                "-I" + str(ROOT / "upstream/runtime/engine/include"),
                str(ROOT / "tests/ui/native_pc_window_coordinator_cpu.cpp"),
                str(ROOT / "native/at1_widescreen.cpp"),
                *[str(ROOT / "native" / (name + ".cpp")) for name in PC_MOUSE_LINK_MODULES],
                *sdl,
                "-o", str(binary)
            ], check=True, timeout=180)
            subprocess.run([str(binary)], check=True, timeout=30,
                           env={**os.environ, "ASAN_OPTIONS": "detect_leaks=0"})

    def test_retail_chrome_glyph_canvas_and_source_hit_bounds(self):
        with tempfile.TemporaryDirectory() as directory:
            binary = Path(directory) / "native-pc-window"
            subprocess.run([
                *shlex.split(os.environ.get("CXX", "g++")), "-std=c++20", "-O1", "-g",
                "-Wall", "-Wextra", "-Werror", "-Wno-misleading-indentation", "-Wno-error=deprecated-declarations",
                "-ffunction-sections", "-fdata-sections", "-Wl,--gc-sections",
                "-fsanitize=address,undefined", "-fno-sanitize-recover=all", "-no-pie", "-pthread",
                "-I" + str(ROOT / "native"), "-I" + str(ROOT / "upstream/runtime/runtime/include"),
                "-I" + str(ROOT / "upstream/runtime/host"),
                str(ROOT / "tests/ui/native_pc_window_cpu.cpp"), "-o", str(binary)
            ], check=True, timeout=120)
            subprocess.run([str(binary)], check=True, timeout=30,
                           env={**os.environ, "ASAN_OPTIONS": "detect_leaks=0"})

if __name__ == "__main__":
    unittest.main()
