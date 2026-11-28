"""Verify the staged block used by the native stream's real refill path."""
from pathlib import Path
import os
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]


class NativeMusicSourceBlock(unittest.TestCase):
    def test_retry_retains_pcm_without_rereading_source(self):
        compiler = os.environ.get("CXX") or shutil.which("g++")
        if not compiler:
            self.skipTest("C++20 compiler unavailable")
        with tempfile.TemporaryDirectory() as tmp:
            binary = Path(tmp) / "music-block"
            subprocess.run([
                compiler, "-std=c++20", "-O1", "-Wall", "-Wextra", "-Werror",
                "-fsanitize=address,undefined", "-fno-sanitize-recover=all", "-no-pie",
                "-I" + str(ROOT / "upstream/runtime/runtime/src/iop"),
                str(ROOT / "tests/audio/native_music_source_block_cpu.cpp"), "-o", str(binary),
            ], check=True, timeout=45)
            env = os.environ.copy()
            # Container ptrace forbids LeakSanitizer; address/UB checks remain on.
            env["ASAN_OPTIONS"] = env.get("ASAN_OPTIONS", "") + ":detect_leaks=0"
            subprocess.run([str(binary)], check=True, timeout=10, env=env)

    def test_production_stream_scheduling(self):
        compiler = os.environ.get("CXX") or shutil.which("g++")
        if not compiler:
            self.skipTest("C++20 compiler unavailable")
        runtime = ROOT / "upstream/runtime/runtime/src/iop"
        with tempfile.TemporaryDirectory() as tmp:
            binary = Path(tmp) / "music-stream"
            subprocess.run([
                compiler, "-std=c++20", "-O1", "-Wall", "-Wextra", "-Werror",
                "-fsanitize=undefined", "-fno-sanitize-recover=all",
                "-I" + str(runtime), "-I" + str(ROOT / "third_party/bozo_native_irx/include"),
                str(ROOT / "tests/audio/native_music_stream_schedule_cpu.cpp"),
                str(runtime / "native_lossless_stream.cpp"), "-o", str(binary),
            ], check=True, timeout=60)
            subprocess.run([str(binary)], check=True, timeout=10)


if __name__ == "__main__":
    unittest.main()
