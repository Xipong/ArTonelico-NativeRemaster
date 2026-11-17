"""Bounded picture-pace regression and production wiring, without game assets."""
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest
ROOT = Path(__file__).resolve().parents[1]
RUNTIME = ROOT / 'upstream/runtime'
class FilmPace(unittest.TestCase):
    def test_pace(self):
        cxx = os.environ.get('CXX') or shutil.which('g++') or shutil.which('clang++')
        if not cxx:
            self.skipTest('C++ compiler unavailable')
        with tempfile.TemporaryDirectory() as tmp:
            binary = Path(tmp) / 'pace'
            subprocess.run([cxx, '-std=c++20', '-O2', '-I'+str(RUNTIME/'runtime/include'),
                            str(RUNTIME/'tests/pace.cpp'), '-o', str(binary)], check=True)
            subprocess.run([str(binary)], check=True)
    def test_wiring_and_load_reset(self):
        kernel = (RUNTIME/'runtime/src/kernel.cpp').read_text()
        ipu = (RUNTIME/'runtime/src/ipu/ipu.cpp').read_text()
        self.assertIn('g_pace.decoder(frame_count())', kernel)
        self.assertIn('if (decoded != g_pace_decoded)', kernel)
        self.assertIn('g_pace.every > 1 || trace_film', kernel)
        state = kernel[kernel.index('void state('):]
        self.assertIn('g_pace.film_until = 0;', state)
        self.assertIn('g_pace_decoded = ipu::decode_commands();', state)
        self.assertNotIn('s.pod(g_pace.film_until)', state)
        self.assertIn('return g_commands[kIdec] + g_commands[kBdec] + g_commands[kVdec] + g_commands[kFdec] + g_commands[kCsc];', ipu)
if __name__ == '__main__':
    unittest.main()
