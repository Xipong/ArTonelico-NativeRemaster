"""Production music loop mapping and bounded loop-capture contracts."""
import json
import os
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]


class NativeMusicLoop(unittest.TestCase):
    def run_fixture(self, case, *, capture=False):
        with tempfile.TemporaryDirectory() as tmp:
            exe = Path(tmp) / case
            subprocess.run([os.environ.get('CXX', 'g++'), '-std=c++20', '-O0',
                            '-Wall', '-Wextra', '-Werror', '-fsanitize=undefined',
                            '-fno-sanitize-recover=all', '-I' + str(ROOT / 'native'),
                            '-I' + str(ROOT / 'upstream/runtime/runtime/include'),
                            str(ROOT / f'tests/audio/native_music_loop_{case}_cpu.cpp'),
                            str(ROOT / 'native/at1_native_music.cpp'), '-o', str(exe)], check=True)
            if capture:
                result = subprocess.run([str(exe)], check=True, capture_output=True, text=True)
                return json.loads(result.stdout)
            subprocess.run([str(exe)], check=True)

    def test_mapper_ubsan(self):
        self.run_fixture('mapper')

    def test_capture_ubsan(self):
        data = self.run_fixture('capture', capture=True)
        self.assertEqual(data['dropped'], 73)
        self.assertEqual(len(data['records']), 128)


if __name__ == '__main__':
    unittest.main()
