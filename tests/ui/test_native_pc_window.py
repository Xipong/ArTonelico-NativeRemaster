"""System PC-page composition and input in the original game scene."""
from pathlib import Path
import os
import importlib.util
import shlex
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]


class NativePcWindow(unittest.TestCase):
    def test_source_scene_coordinator_and_deferred_ack(self):
        profile = ROOT / "tests/native_input_link_profiles.py"
        self.assertTrue(profile.is_file() and not profile.is_symlink())
        spec = importlib.util.spec_from_file_location("_pc_window_link_profile", profile)
        module = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(module)
        with tempfile.TemporaryDirectory() as directory:
            binary = Path(directory) / "native-pc-window-coordinator"
            sdl = []
            if os.environ.get("AT1_PC_WINDOW_SDL") == "1":
                sdl = ["-DAT1_PC_WINDOW_SDL", "-I" + os.environ["SDL2_INCLUDE_DIR"],
                       str(ROOT / "upstream/runtime/host/keymap.cpp"),
                       os.environ.get("SDL2_LIBRARY", "-lSDL2")]
            subprocess.run([
                *shlex.split(os.environ.get("CXX", "g++")), "-std=c++20", "-O1", "-g",
                "-Wall", "-Wextra", "-Werror", "-Wno-misleading-indentation", "-Wno-error=deprecated-declarations",
                "-ffunction-sections", "-fdata-sections", "-Wl,--gc-sections",
                "-fsanitize=address,undefined", "-fno-sanitize-recover=all", "-no-pie", "-pthread",
                "-I" + str(ROOT / "native"), "-I" + str(ROOT / "upstream/runtime/runtime/include"),
                "-I" + str(ROOT / "upstream/runtime/host"),
                str(ROOT / "tests/ui/native_pc_window_coordinator_cpu.cpp"),
                *[str(ROOT / "native" / (name + ".cpp")) for name in module.PC_MOUSE_LINK_MODULES],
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

    def test_producer_mirrors(self):
        for name in ("at1_system_menu.cpp", "at1_desktop_pointer.cpp"):
            self.assertFalse((ROOT / "upstream/runtime/runtime/src" / name).exists())
        self.assertFalse((ROOT / "upstream/runtime/runtime/include/at1_system_menu.hpp").exists())
        name = "at1_desktop_pointer.hpp"
        self.assertEqual((ROOT / "native" / name).read_bytes(),
                         (ROOT / "upstream/runtime/runtime/include" / name).read_bytes())


if __name__ == "__main__":
    unittest.main()
