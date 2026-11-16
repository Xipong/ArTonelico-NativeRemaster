"""Original-source icon draw leaf -> GIF packets -> original 20x22 pixels."""
import hashlib
import os
from pathlib import Path
import shlex
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]


class NativePromptIcons(unittest.TestCase):
    def test_original_packet_icons(self):
        if not os.environ.get("AT1_PROMPT_ELF"):
            self.skipTest("AT1_PROMPT_ELF must identify the user's original retail ELF")
        elf = Path(os.environ["AT1_PROMPT_ELF"])
        self.assertEqual(hashlib.sha256(elf.read_bytes()).hexdigest(),
                         "2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15")
        with tempfile.TemporaryDirectory() as directory:
            binary = str(Path(directory) / "native-prompt-icons")
            command = [*shlex.split(os.environ.get("CXX", "g++")), "-std=c++20", "-O1",
                       "-Wall", "-Wextra", "-Werror", "-pthread",
                       "-I" + str(ROOT / "native"),
                       "-I" + str(ROOT / "upstream/runtime/runtime/include"),
                       str(ROOT / "tests/native_prompt_icons_cpu.cpp"), "-o", binary]
            subprocess.run(command, check=True, timeout=90)
            subprocess.run([binary, str(elf)], check=True, timeout=30)

    def test_runtime_mirrors(self):
        for suffix, destination in [("cpp", "src"), ("hpp", "include")]:
            filename = "at1_input_prompts." + suffix
            self.assertEqual((ROOT / "native" / filename).read_bytes(),
                             (ROOT / "upstream/runtime/runtime" / destination / filename).read_bytes())


if __name__ == "__main__":
    unittest.main()
