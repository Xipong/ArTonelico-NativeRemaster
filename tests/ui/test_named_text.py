"""Pure UTF-8 named-template parsing and expansion with synthetic values."""
import os
from pathlib import Path
import shlex
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]


class NamedText(unittest.TestCase):
    def test_templates(self):
        with tempfile.TemporaryDirectory() as directory:
            binary = Path(directory) / 'named-text'
            subprocess.run([
                *shlex.split(os.environ.get('CXX', 'c++')), '-std=c++20', '-Wall',
                '-Wextra', '-Werror', '-I' + str(ROOT / 'native'),
                str(ROOT / 'tests/ui/named_text_cpu.cpp'), '-o', str(binary),
            ], check=True)
            subprocess.run([str(binary)], check=True)
