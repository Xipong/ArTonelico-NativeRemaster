"""Bounded upstream IDCT differential test, no disc or full game build."""
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
RUNTIME = ROOT / "upstream/runtime"

class IpuIdct(unittest.TestCase):
    def test_exact_decoder_domain(self):
        cxx = os.environ.get("CXX") or shutil.which("clang++") or shutil.which("g++")
        if not cxx:
            self.skipTest("C++ compiler unavailable")
        with tempfile.TemporaryDirectory() as directory:
            binary = Path(directory) / "idct"
            subprocess.run([cxx, "-std=c++20", "-O2", "-ffp-contract=off",
                "-I" + str(RUNTIME / "runtime/src"),
                str(RUNTIME / "runtime/src/ipu/idct.cpp"),
                str(RUNTIME / "tests/idct_exact.cpp"), "-o", str(binary)], check=True)
            subprocess.run([str(binary), "20000"], check=True)

    def test_production_wiring(self):
        source = (RUNTIME / "runtime/src/ipu/ipu.cpp").read_text()
        cmake = (RUNTIME / "CMakeLists.txt").read_text()
        self.assertIn('#include "idct.hpp"', source)
        self.assertIn("idct(f, out);", source)
        self.assertNotIn("void idct(", source)
        self.assertIn("runtime/src/ipu/idct.cpp", cmake)
        self.assertIn('PROPERTIES COMPILE_OPTIONS "-ffp-contract=off"', cmake)

if __name__ == "__main__":
    unittest.main()
