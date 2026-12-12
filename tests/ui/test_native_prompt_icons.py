"""Original-source icon draw leaf -> native rectangles -> original 20x22 pixels."""
import hashlib
import os
from pathlib import Path
import tempfile
import unittest

from ui_component import CORE, WARNINGS, NativeProgram, run_native


class NativePromptIcons(unittest.TestCase):
    def test_original_source_icons(self):
        source = os.environ.get("AT1_PROMPT_ELF") or os.environ.get("AT1_ELF")
        if not source:
            self.skipTest("requires the original retail ELF (portable --aot or AT1_PROMPT_ELF)")
        elf = Path(source)
        self.assertEqual(hashlib.sha256(elf.read_bytes()).hexdigest(),
                         "2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15")
        with tempfile.TemporaryDirectory() as directory:
            program = NativeProgram(('tests/ui/native_prompt_icons_cpu.cpp',), CORE,
                                    ('-O1', *WARNINGS, '-pthread'), compiler='g++', timeout=90)
            run_native(program.build(Path(directory) / 'native-prompt-icons'), elf)


if __name__ == '__main__':
    unittest.main()
