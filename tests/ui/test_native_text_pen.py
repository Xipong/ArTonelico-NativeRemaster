from pathlib import Path
import os
import shlex
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]


class NativeTextPen(unittest.TestCase):
    def test_production_line_layout(self):
        with tempfile.TemporaryDirectory() as directory:
            binary = str(Path(directory) / "native-text-pen")
            subprocess.run([*shlex.split(os.environ.get("CXX", "g++")),
                            "-std=c++20", "-O2", "-Wall", "-Wextra", "-Werror",
                            str(ROOT / "tests/ui/native_text_pen_cpu.cpp"), "-o", binary],
                           check=True, timeout=60)
            subprocess.run([binary], check=True, timeout=10)



if __name__ == "__main__":
    unittest.main()
