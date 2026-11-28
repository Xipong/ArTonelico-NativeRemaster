"""Production PC producer + modal coordinator + present ACK + host transaction."""
import os
import importlib.util
from pathlib import Path
import shlex
import subprocess
import tempfile
import unittest

def _link_profile():
    path=(Path(__file__).parents[1] / 'native_input_link_profiles.py')
    if not path.is_file() or path.is_symlink():
        raise ValueError('native input link profile missing/symlink')
    spec=importlib.util.spec_from_file_location('_native_pc_mouse_link_profile',path)
    module=importlib.util.module_from_spec(spec);spec.loader.exec_module(module)
    return module.PC_MOUSE_LINK_MODULES

PC_MOUSE_LINK_MODULES = _link_profile()

ROOT = Path(__file__).resolve().parents[2]


class NativePcMouse(unittest.TestCase):
    def test_presented_pc_row_consumer(self):
        with tempfile.TemporaryDirectory() as directory:
            binary = str(Path(directory) / "native-pc-mouse")
            command = [*shlex.split(os.environ.get("CXX", "g++")), "-std=c++20", "-O1", "-g",
                       "-Wall", "-Wextra", "-Werror", "-Wno-misleading-indentation", "-ffunction-sections", "-fdata-sections",
                       "-Wl,--gc-sections", "-pthread", "-I" + str(ROOT / "native"),
                       "-I" + str(ROOT / "upstream/runtime/runtime/include"),
                       "-I" + str(ROOT / "upstream/runtime/host"),
                       str(ROOT / "tests/input/native_pc_mouse_cpu.cpp")]
            command += [str(ROOT / "native" / (name + ".cpp")) for name in PC_MOUSE_LINK_MODULES]
            if os.environ.get("AT1_PC_WHEEL_SDL") == "1":
                command += [str(ROOT / "upstream/runtime/host/keymap.cpp"), "-DAT1_PC_WHEEL_SDL", "-I" + os.environ["SDL2_INCLUDE_DIR"],
                            os.environ.get("SDL2_LIBRARY", "-lSDL2")]
            if os.environ.get("AT1_PC_MOUSE_SANITIZE") == "1":
                command += ["-fsanitize=address,undefined", "-fno-sanitize-recover=all", "-no-pie"]
            subprocess.run([*command, "-o", binary], check=True, timeout=180)
            subprocess.run([binary], check=True, timeout=30)

    def test_runtime_uses_canonical_pointer_and_system_sources(self):
        cmake = (ROOT / "upstream/runtime/CMakeLists.txt").read_text()
        for name in ("at1_system_menu", "at1_desktop_pointer"):
            self.assertIn("${AT1_NATIVE_SOURCE_DIR}/" + name + ".cpp", cmake)
            for suffix, folder in (("cpp", "src"), ("hpp", "include")):
                file = name + "." + suffix
                self.assertTrue((ROOT / "native" / file).is_file(), file)
                self.assertFalse((ROOT / "upstream/runtime/runtime" / folder / file).exists(), file)


if __name__ == "__main__":
    unittest.main()


