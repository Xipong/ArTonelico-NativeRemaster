"""Run the actual native label consumer with controlled EE/UI boundaries."""
from pathlib import Path
import os
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tests'))
from native_ui_text_build import ui_text_sources


class NativeLabelEditsCPU(unittest.TestCase):
    def test_native_host_label_overrides(self):
        runtime = ROOT / "upstream/runtime/runtime"
        self.assertFalse((runtime / "src/at1_ui_text.cpp").exists())
        with tempfile.TemporaryDirectory() as cwd:
            exe = Path(cwd) / "label-edits"
            subprocess.run([
                os.environ.get("CXX", "g++"), "-std=c++20", "-O1",
                "-ffunction-sections", "-fdata-sections", "-Wl,--gc-sections",
                "-I", ROOT / "native", "-I", runtime / "include", ROOT / "tests/ui/native_label_edits_cpu.cpp", *ui_text_sources(ROOT),
                "-o", exe,
            ], check=True)
            with tempfile.TemporaryDirectory() as profile:
                subprocess.run([exe], cwd=profile, check=True)


if __name__ == "__main__":
    unittest.main()
