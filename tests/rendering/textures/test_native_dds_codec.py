"""Standalone native DDS view bounds; no renderer, files, VRAM or artwork."""
from pathlib import Path
import os
import shlex
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[3]


class NativeDDSCodec(unittest.TestCase):
    def test_borrowed_view_index_arithmetic(self):
        with tempfile.TemporaryDirectory(prefix='at1-dds-view-') as tmp:
            binary = Path(tmp)/'dds-view'
            command = [*shlex.split(os.environ.get('CXX', 'g++')),
                       '-std=c++20', '-O1', '-g', '-Wall', '-Wextra', '-Werror',
                       '-I'+str(ROOT/'upstream/runtime/runtime/src/render/gpu'),
                       str(ROOT/'tests/rendering/textures/native_dds_view_test.cpp'), '-o', str(binary)]
            if os.environ.get('AT1_HD_SANITIZE') == '1':
                command += ['-fsanitize=address,undefined', '-fno-sanitize-recover=all',
                            '-fno-omit-frame-pointer', '-no-pie']
            subprocess.run(command, check=True, timeout=60)
            result = subprocess.run([str(binary)], capture_output=True, text=True, timeout=30)
            self.assertEqual(result.returncode, 0, result.stdout+result.stderr)
            self.assertIn('NATIVE_DDS_VIEW PASS', result.stdout)


if __name__ == '__main__':
    unittest.main()
