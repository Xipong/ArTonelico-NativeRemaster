"""Real PC-page producer and pointer consumer in the modern window domain."""
from pathlib import Path
import os
import shlex
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]


class NativePcWindow(unittest.TestCase):
    def test_modern_page_and_presented_pointer(self):
        with tempfile.TemporaryDirectory() as directory:
            binary = Path(directory) / "native-pc-window"
            subprocess.run([
                *shlex.split(os.environ.get("CXX", "g++")), "-std=c++20", "-O1", "-g",
                "-Wall", "-Wextra", "-Werror", "-Wno-misleading-indentation", "-Wno-error=deprecated-declarations",
                "-ffunction-sections", "-fdata-sections", "-Wl,--gc-sections",
                "-fsanitize=address,undefined", "-fno-sanitize-recover=all", "-no-pie", "-pthread",
                "-I" + str(ROOT / "native"), "-I" + str(ROOT / "upstream/runtime/runtime/include"),
                "-I" + str(ROOT / "upstream/runtime/host"),
                str(ROOT / "tests/native_pc_window_cpu.cpp"), "-o", str(binary)
            ], check=True, timeout=120)
            subprocess.run([str(binary)], check=True, timeout=30,
                           env={**os.environ, "ASAN_OPTIONS": "detect_leaks=0"})

    def test_producer_mirrors(self):
        for name, folder in (("at1_pc_layout.hpp", "include"),
                             ("at1_system_menu.hpp", "include"), ("at1_system_menu.cpp", "src")):
            self.assertEqual((ROOT / "native" / name).read_bytes(),
                             (ROOT / "upstream/runtime/runtime" / folder / name).read_bytes())


if __name__ == "__main__":
    unittest.main()
