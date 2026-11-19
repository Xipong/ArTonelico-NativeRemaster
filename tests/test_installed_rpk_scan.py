"""Production RPK traversal: exact bytes, bounded opens, mutations and cleanup."""
import os
from pathlib import Path
import shlex
import subprocess
import sys
import tempfile
import unittest

PROJECT = Path(__file__).resolve().parents[1]


@unittest.skipUnless(sys.platform == 'linux', 'POSIX disposable-file fixture')
class InstalledRpkScanTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.temp = tempfile.TemporaryDirectory(prefix='at1-rpk-scan-')
        cls.addClassCleanup(cls.temp.cleanup)
        cls.root = Path(cls.temp.name)
        cls.exe = cls.root / 'scan-test'
        subprocess.run([
            *shlex.split(os.environ.get('CXX', 'g++')), '-std=c++20', '-O2', '-Wall', '-Wextra', '-Werror',
            '-fsanitize=undefined', '-fno-sanitize-recover=all', '-I' + str(PROJECT / 'native'),
            PROJECT / 'tests/installed_rpk_scan_cpu.cpp', '-o', cls.exe,
        ], check=True, timeout=90)

    def run_case(self, mode):
        with tempfile.TemporaryDirectory(dir=self.root) as root:
            return subprocess.run([self.exe, mode, root], text=True, capture_output=True, check=True, timeout=30)

    def test_complete_bytes_one_scoped_open_per_member_and_fresh_repeat(self):
        result = self.run_case('scan')
        self.assertIn('scan PASS', result.stdout)
        self.assertIn('opens=4', result.stdout)
        self.assertIn('peak_handles=1', result.stdout)
        self.assertIn('repeat_opens=4', result.stdout)

    def test_replaced_linked_and_same_size_modified_members_refused(self):
        for mode in ('changed-before', 'changed-during', 'changed-last', 'replaced', 'link'):
            with self.subTest(mode=mode):
                self.assertIn('refused; live=0', self.run_case(mode).stdout)

    def test_read_inspect_and_sink_exceptions_release_current_handle(self):
        for mode in ('throw-read', 'throw-inspect', 'throw-sink'):
            with self.subTest(mode=mode):
                self.assertIn('refused; live=0', self.run_case(mode).stdout)

    def test_shipping_header_mirror(self):
        self.assertEqual((PROJECT / 'native/at1_installed_rpk.hpp').read_bytes(),
                         (PROJECT / 'upstream/runtime/runtime/include/at1_installed_rpk.hpp').read_bytes())


if __name__ == '__main__':
    unittest.main()
