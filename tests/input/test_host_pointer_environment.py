"""Check the production native pointer transport without SDL or game data."""
from pathlib import Path
import os
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]


class HostPointerEnvironment(unittest.TestCase):
    def test_context_revokes_existing_and_future_commands(self):
        compiler = os.environ.get("CXX") or shutil.which("c++")
        if not compiler:
            self.skipTest("C++20 compiler unavailable")
        with tempfile.TemporaryDirectory() as directory:
            binary = str(Path(directory) / "pointer-environment")
            subprocess.run([compiler, "-std=c++20", "-O2", "-Wall", "-Wextra", "-Werror",
                            "-I" + str(ROOT / "upstream/runtime/host"),
                            str(ROOT / "tests/input/host_pointer_environment.cpp"), "-o", binary], check=True)
            subprocess.run([binary], check=True, timeout=10)


if __name__ == "__main__":
    unittest.main()
