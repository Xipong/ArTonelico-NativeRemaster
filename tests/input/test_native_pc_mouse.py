"""Production PC producer + modal coordinator + present ACK + host transaction."""
import os
import sys
from pathlib import Path
import shlex
import subprocess
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from native_input_link_profiles import PC_MOUSE_LINK_MODULES
from sdl_host_build import sdl_flags

ROOT = Path(__file__).resolve().parents[2]


class NativePcMouse(unittest.TestCase):
    def test_presented_pc_row_consumer(self):
        with tempfile.TemporaryDirectory() as directory:
            binary = str(Path(directory) / "native-pc-mouse")
            command = [*shlex.split(os.environ.get("CXX", "g++")), "-std=c++20", "-O1", "-g",
                       "-Wall", "-Wextra", "-Werror", "-Wno-misleading-indentation", "-ffunction-sections", "-fdata-sections",
                       "-Wl,--gc-sections", "-pthread", "-I" + str(ROOT / "native"),
                       "-I" + str(ROOT / "upstream/runtime/runtime/include"),
                       "-I" + str(ROOT / "upstream/runtime/engine/include"),
                       "-I" + str(ROOT / "upstream/runtime/host"),
                       str(ROOT / "tests/input/native_pc_mouse_cpu.cpp")]
            command += [str(ROOT / "native" / (name + ".cpp")) for name in PC_MOUSE_LINK_MODULES]
            if os.environ.get("AT1_PC_WHEEL_SDL") == "1":
                flags, libs = sdl_flags()
                command += ["-DAT1_PC_WHEEL_SDL", *flags, ROOT / "upstream/runtime/host/keymap.cpp", *libs]
            if os.environ.get("AT1_PC_MOUSE_SANITIZE") == "1":
                command += ["-fsanitize=address,undefined", "-fno-sanitize-recover=all", "-no-pie"]
            subprocess.run([*command, "-o", binary], check=True, timeout=180)
            subprocess.run([binary], check=True, timeout=30)



if __name__ == "__main__":
    unittest.main()


