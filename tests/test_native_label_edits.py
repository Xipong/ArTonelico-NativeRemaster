"""Run the actual native label consumer with controlled EE/UI boundaries."""
from pathlib import Path
import os
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]


class NativeLabelEditsCPU(unittest.TestCase):
    def test_native_host_label_overrides(self):
        runtime = ROOT / "upstream/runtime/runtime"
        self.assertEqual(
            (ROOT / "native/at1_ui_text.cpp").read_bytes(),
            (runtime / "src/at1_ui_text.cpp").read_bytes(),
        )
        with tempfile.TemporaryDirectory() as cwd:
            exe = Path(cwd) / "label-edits"
            subprocess.run([
                os.environ.get("CXX", "g++"), "-std=c++20", "-O1",
                "-ffunction-sections", "-fdata-sections", "-Wl,--gc-sections",
                "-I", runtime / "include", ROOT / "tests/native_label_edits_cpu.cpp",
                "-o", exe,
            ], check=True)
            for qa in ("0", "1"):
                env = dict(os.environ, AT1_NATIVE_INVENTORY_NAMES_QA=qa)
                with tempfile.TemporaryDirectory() as profile:
                    subprocess.run([exe], cwd=profile, env=env, check=True)


if __name__ == "__main__":
    unittest.main()
