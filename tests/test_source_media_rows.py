"""Native media-menu values are read without Cpu, window, renderer or game files."""
from pathlib import Path
import os
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]


class SourceMediaRows(unittest.TestCase):
    def test_media_mapping_and_identity(self):
        compiler = os.environ.get("CXX") or shutil.which("c++")
        if not compiler:
            self.skipTest("C++20 compiler unavailable")
        with tempfile.TemporaryDirectory() as directory:
            binary = str(Path(directory) / "media-rows")
            subprocess.run([compiler, "-std=c++20", "-O1", "-Wall", "-Wextra", "-Werror",
                            "-fsanitize=address,undefined", "-fno-sanitize-recover=all", "-no-pie",
                            "-I" + str(ROOT / "native"), str(ROOT / "tests/source_media_rows.cpp"),
                            "-o", binary], check=True)
            environment = os.environ.copy()
            environment["ASAN_OPTIONS"] = environment.get("ASAN_OPTIONS", "") + ":detect_leaks=0"
            subprocess.run([binary], check=True, timeout=10, env=environment)

    def test_exported_media_header_compiles(self):
        from native_header_delivery import check_resource_header
        check_resource_header('at1_source_media.hpp')


if __name__ == "__main__":
    unittest.main()
