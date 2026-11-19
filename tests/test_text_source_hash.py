"""Actual RPK source hasher: complete-byte streaming, SHA and refusal paths."""
import hashlib
import os
from pathlib import Path
import shlex
import subprocess
import tempfile
import unittest

PROJECT = Path(__file__).resolve().parents[1]


class TextSourceHashTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.temp = tempfile.TemporaryDirectory(prefix='at1-source-hash-')
        cls.addClassCleanup(cls.temp.cleanup)
        cls.root = Path(cls.temp.name)
        cls.exe = cls.root / 'source-hash'
        subprocess.run([
            *shlex.split(os.environ.get('CXX', 'g++')), '-std=c++20', '-O2', '-g0',
            '-ffunction-sections', '-fdata-sections', '-I' + str(PROJECT / 'native'),
            '-I' + str(PROJECT / 'upstream/runtime/runtime/include'),
            PROJECT / 'tests/text_source_hash_cpu.cpp', '-Wl,--gc-sections', '-o', cls.exe,
        ], check=True, timeout=90)
        cls.input = cls.root / 'input.bin'
        data = bytes(range(251)) * 10001 + b'last-partial-block'
        cls.input.write_bytes(data)
        cls.digest = hashlib.sha256(data).hexdigest()

    def case(self, mode):
        return subprocess.run([self.exe, mode, self.input, self.digest], check=True,
                              text=True, capture_output=True, timeout=30).stdout

    def test_sequential_and_positioned_hashes_match_independent_sha256(self):
        for mode in ('scan', 'positioned'):
            with self.subTest(mode=mode):
                self.assertIn('PASS full SHA, fresh repeat, same-size corruption detected', self.case(mode))

    def test_malformed_failed_and_out_of_bounds_scans_refused_without_retry(self):
        for mode in ('short', 'long', 'empty', 'throw', 'read-failure', 'zero', 'too-large', 'no-reader'):
            with self.subTest(mode=mode):
                self.assertIn('refused without fallback', self.case(mode))

    def test_shipping_text_source_mirrors(self):
        for name, folder in [('at1_text_source.hpp', 'include'), ('at1_text_overlay.cpp', 'src'),
                             ('at1_text_bootstrap.cpp', 'src')]:
            with self.subTest(name=name):
                self.assertEqual((PROJECT / 'native' / name).read_bytes(),
                                 (PROJECT / 'upstream/runtime/runtime' / folder / name).read_bytes())


if __name__ == '__main__':
    unittest.main()
