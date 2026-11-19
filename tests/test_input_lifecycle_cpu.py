"""Native controller-lifetime core consumed by the actual SDL window adapter."""
from pathlib import Path
import os
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]


class InputLifecycle(unittest.TestCase):
    def test_physical_release_and_delayed_input(self):
        compiler = os.environ.get("CXX") or shutil.which("c++")
        if not compiler:
            self.skipTest("C++20 compiler unavailable")
        with tempfile.TemporaryDirectory() as directory:
            binary = str(Path(directory) / "input-lifecycle")
            subprocess.run([compiler, "-std=c++20", "-O1", "-Wall", "-Wextra", "-Werror",
                            "-fsanitize=address,undefined", "-fno-sanitize-recover=all", "-no-pie",
                            "-I" + str(ROOT / "native"),
                            "-I" + str(ROOT / "upstream/runtime/host"),
                            str(ROOT / "tests/input_lifecycle_cpu.cpp"),
                            "-o", binary], check=True)
            environment = os.environ.copy()
            environment["ASAN_OPTIONS"] = environment.get("ASAN_OPTIONS", "") + ":detect_leaks=0"
            subprocess.run([binary], check=True, timeout=10, env=environment)

    def test_runtime_mirror(self):
        self.assertEqual((ROOT / "native/at1_input_lifecycle.hpp").read_bytes(),
                         (ROOT / "upstream/runtime/runtime/include/at1_input_lifecycle.hpp").read_bytes())


if __name__ == "__main__":
    unittest.main()
