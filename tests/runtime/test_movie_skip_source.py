"""Execute the pinned original post-frame movie skip gate, without media or saves."""
from pathlib import Path
import hashlib
import os
import shutil
import subprocess
import tempfile
import sys
import unittest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from retail_test_inputs import private_path
GENERATED = private_path('generated/retail-2f0a3fe2-text-ascii', 'AT1_GENERATED')
UNIT = GENERATED/'unit_0013.cpp' if GENERATED else None
SHA = '793cd929ef03f316d8622248045afe0a0c3c2207938d8ccceaf859ec432820e2'


def gate(source):
    if hashlib.sha256(source.encode()).hexdigest() != SHA:
        raise ValueError('movie unit SHA-256 drift')
    # Start only after a displayed frame is available. Earlier decode/wait calls
    # and their scheduling are deliberately not substituted or claimed here.
    start = '    set32(c.r[15], ld32((c.r[16].w[0] + 200u)));\n    c.r[15].d[0] = c.r[15].d[0] < static_cast<std::uint64_t>(31ll) ? 1ull : 0ull;'
    end = 'L_0014CF30:\n'
    assert source.count(start) == 1 and source.count(end) == 1
    return start + source.split(start, 1)[1].split(end, 1)[0]


class MovieSkipSource(unittest.TestCase):
    def test_exact_source_drift_rejected(self):
        if UNIT is None or not UNIT.is_file(): self.skipTest('private original AOT unavailable')
        with self.assertRaisesRegex(ValueError, 'SHA-256 drift'):
            gate(UNIT.read_text()+'\n')

    def test_original_post_frame_skip_gate(self):
        if UNIT is None or not UNIT.is_file(): self.skipTest('private original AOT unavailable')
        compiler = os.environ.get('CXX') or shutil.which('g++')
        if not compiler: self.skipTest('existing C++20 compiler unavailable')
        code = (ROOT/'tests/runtime/movie_skip_source.cpp').read_text()
        self.assertEqual(code.count('/* ORIGINAL_GATE */'), 1)
        code = code.replace('/* ORIGINAL_GATE */', gate(UNIT.read_text()))
        with tempfile.TemporaryDirectory() as directory:
            source, exe = Path(directory)/'gate.cpp', Path(directory)/'gate'
            source.write_text(code)
            flags = os.environ.get('AT1_TEST_CXXFLAGS', '-fsanitize=undefined -fno-sanitize-recover=all').split()
            run = subprocess.run([compiler, '-std=c++20', '-O1', *flags, str(source), '-o', str(exe)], capture_output=True, text=True, timeout=60)
            self.assertEqual(run.returncode, 0, run.stdout+run.stderr)
            run = subprocess.run([str(exe)], capture_output=True, text=True, timeout=30)
            self.assertEqual(run.returncode, 0, run.stdout+run.stderr)
            self.assertIn('896 original movie skip cases', run.stdout)

if __name__ == '__main__': unittest.main()
