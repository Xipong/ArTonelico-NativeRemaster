"""Native current/max and burst text layout with optional original glyph masks."""
import hashlib
import os
from pathlib import Path
import shlex
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]


class BattleNumbers(unittest.TestCase):
    def test_scoped_numeric_runs(self):
        with tempfile.TemporaryDirectory() as directory:
            program = Path(directory) / 'battle-numbers'
            args = [*shlex.split(os.environ.get('CXX', 'c++')), '-std=c++20', '-Werror',
                    '-Wall', '-Wextra', '-O1', '-I'+str(ROOT / 'native'),
                    '-I'+str(ROOT / 'upstream/runtime/runtime/include'),
                    str(ROOT / 'tests/ui/native_battle_numbers_cpu.cpp'), '-o', str(program)]
            subprocess.run(args, check=True)
            atlas = os.environ.get('AT1_BATTLE_ATLAS')
            if atlas:
                self.assertEqual(hashlib.sha256(Path(atlas).read_bytes()).hexdigest(),
                                 '26ad39b9aec4b37b82a0bcdc2634e6e3a7bc44e8105af8e689f7af94b135469a')
            fixture = Path(directory) / 'authored.at1text'
            subprocess.run([str(program), str(fixture), *([atlas] if atlas else [])], check=True)
