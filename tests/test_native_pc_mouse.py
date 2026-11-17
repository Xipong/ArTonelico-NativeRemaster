"""Production PC producer + modal coordinator + present ACK + host transaction."""
import os
from pathlib import Path
import shlex
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]


class NativePcMouse(unittest.TestCase):
    def test_presented_pc_row_consumer(self):
        with tempfile.TemporaryDirectory() as directory:
            binary = str(Path(directory) / "native-pc-mouse")
            command = [*shlex.split(os.environ.get("CXX", "g++")), "-std=c++20", "-O1", "-g",
                       "-Wall", "-Wextra", "-Werror", "-Wno-misleading-indentation", "-ffunction-sections", "-fdata-sections",
                       "-Wl,--gc-sections", "-pthread", "-I" + str(ROOT / "native"),
                       "-I" + str(ROOT / "upstream/runtime/runtime/include"),
                       "-I" + str(ROOT / "upstream/runtime/host"),
                       str(ROOT / "tests/native_pc_mouse_cpu.cpp")]
            command += [str(ROOT / "native" / (name + ".cpp")) for name in (
                "at1_pointer", "at1_pointer_runtime", "at1_dialogue_pointer",
                "at1_crafting_pointer", "at1_recipe_pointer", "at1_items_pointer", "at1_items_categories", "at1_items_confirmation", "at1_items_target", "at1_shop_pointer", "at1_battle_pointer", "at1_input_prompts")]
            if os.environ.get("AT1_PC_WHEEL_SDL") == "1":
                command += [str(ROOT / "upstream/runtime/host/keymap.cpp"), "-DAT1_PC_WHEEL_SDL", "-I" + os.environ["SDL2_INCLUDE_DIR"],
                            os.environ.get("SDL2_LIBRARY", "-lSDL2")]
            if os.environ.get("AT1_PC_MOUSE_SANITIZE") == "1":
                command += ["-fsanitize=address,undefined", "-fno-sanitize-recover=all", "-no-pie"]
            subprocess.run([*command, "-o", binary], check=True, timeout=180)
            subprocess.run([binary], check=True, timeout=30)

    def test_runtime_mirrors(self):
        for name in ("at1_system_menu", "at1_desktop_pointer"):
            for suffix, folder in (("cpp", "src"), ("hpp", "include")):
                file = name + "." + suffix
                self.assertEqual((ROOT / "native" / file).read_bytes(),
                                 (ROOT / "upstream/runtime/runtime" / folder / file).read_bytes())


if __name__ == "__main__":
    unittest.main()


