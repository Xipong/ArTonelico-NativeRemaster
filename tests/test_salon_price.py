"""Authenticated salon price owner through the production capture and consume code."""
import os
from pathlib import Path
import shlex
import subprocess
import sys
import tempfile
import unittest

from retail_test_inputs import private_path

ROOT = Path(__file__).resolve().parents[1]
ELF = private_path("retail-files/SLPS_256.04", "AT1_ELF")

@unittest.skipUnless(sys.platform.startswith("linux") and ELF is not None, "retail ELF and GNU-style linker required")
class SalonPrice(unittest.TestCase):
    def test_exact_price_owner(self):
        sys.path.insert(0,str(ROOT / "tools"))
        import compile_native_ui_text as ui
        import hashlib
        self.assertEqual(hashlib.sha256(ELF.read_bytes()).hexdigest(),ui.BINDING["elf_sha256"])
        with tempfile.TemporaryDirectory() as out:
            exe=Path(out)/"salon-price"
            sources=("tests/salon_price_cpu.cpp","native/ui/text/composed.cpp","native/ui/text/dialogue.cpp")
            subprocess.run([*shlex.split(os.environ.get("CXX","g++")),"-std=c++20","-O0",
                "-Wall","-Wextra","-Werror","-ffunction-sections","-fdata-sections","-Wl,--gc-sections",
                *("-I"+str(ROOT/d) for d in ("native","tests","upstream/runtime/runtime/include",
                                             "upstream/runtime/core/runtime/include")),
                *(str(ROOT/s) for s in sources),"-o",str(exe)],check=True,timeout=90)
            subprocess.run([str(exe),str(ELF)],check=True,timeout=20)

if __name__=="__main__":
    unittest.main()
