"""Exercise the production replacement adapter with a native, in-memory source."""
from pathlib import Path
import os
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]


class NativeMusicSource(unittest.TestCase):
    def test_native_source_game_adapter(self):
        compiler = os.environ.get("CXX") or shutil.which("g++")
        if not compiler:
            self.skipTest("C++20 compiler unavailable")
        with tempfile.TemporaryDirectory() as tmp:
            binary = Path(tmp) / "music-source"
            subprocess.run([
                compiler, "-std=c++20", "-O1", "-Wall", "-Wextra", "-Werror",
                "-fsanitize=undefined", "-fno-sanitize-recover=all",
                "-I" + str(ROOT / "native"),
                "-I" + str(ROOT / "upstream/runtime/runtime/src/iop"),
                str(ROOT / "tests/audio/native_music_source_cpu.cpp"), "-o", str(binary),
            ], check=True, timeout=45)
            subprocess.run([str(binary)], check=True, timeout=10)


if __name__ == "__main__":
    unittest.main()
