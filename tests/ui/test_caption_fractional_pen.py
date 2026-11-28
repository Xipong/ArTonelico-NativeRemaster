"""One sanitized caption CPU binary; independent pen, trace and endpoint cases."""
from pathlib import Path
import os
import shlex
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
CXX = shlex.split(os.environ.get('CXX', 'g++'))
INCLUDES = ['-I' + str(ROOT / 'native'), '-I' + str(ROOT / 'upstream/runtime/runtime/include')]
WARNINGS = ['-std=c++20', '-Wall', '-Wextra', '-Werror']


class CaptionCPU(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        temp = tempfile.TemporaryDirectory()
        cls.addClassCleanup(temp.cleanup)
        cls.binary = Path(temp.name) / 'caption'
        subprocess.run([*CXX, *WARNINGS, '-O1', '-g', '-ffunction-sections', '-fdata-sections',
                        '-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-no-pie',
                        *INCLUDES, str(ROOT / 'tests/ui/caption_pen_cpu.cpp'), '-Wl,--gc-sections',
                        '-o', str(cls.binary)], check=True, timeout=90)

    def run_case(self, mode, marker):
        result = subprocess.run([str(self.binary), mode], capture_output=True, text=True, timeout=30,
                                env=dict(os.environ, ASAN_OPTIONS='detect_leaks=0:halt_on_error=1'))
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertIn(marker, result.stdout)

    def test_caption_fractional_pen(self):
        self.run_case('pen', 'PASS caption fractional pen, fit, line reset, alignment, atomic fallback')

    def test_caption_geometry(self):
        self.run_case('geometry', 'PASS caption trace provenance, transform ratio, animation dedup, bounded output')
        subprocess.run([*CXX, *WARNINGS, '-fsyntax-only', *INCLUDES,
                        str(ROOT / 'native/at1_texture_labels.cpp')], check=True, timeout=90)

    def test_caption_rejects_legacy_wide_packet_endpoints(self):
        self.run_case('bounds', 'PASS raw caption endpoint gate rejects legacy wide packets')
        self.assertFalse((ROOT / 'upstream/runtime/runtime/src/at1_texture_labels.cpp').exists())


if __name__ == '__main__':
    unittest.main()
