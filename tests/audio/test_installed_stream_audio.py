"""One retail differential, from offline installer to the real native byte backing."""

import json
import os
from pathlib import Path
import shlex
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]


@unittest.skipUnless(sys.platform == 'linux' and os.environ.get('AT1_STREAM_AFS'),
                     'set AT1_STREAM_AFS to the read-only retail STREAM.AFS; Linux/WSL only')
class InstalledStreamAudioTest(unittest.TestCase):
    def test_retail_split_and_native_reads(self):
        archive = Path(os.environ['AT1_STREAM_AFS'])
        with tempfile.TemporaryDirectory(prefix='at1-stream ') as dirname:
            tmp = Path(dirname)
            bank = tmp / 'STREAM.AFS'
            fixture = tmp / 'stream-check'
            script = [sys.executable, '-B', ROOT / 'tools/install_stream_audio.py']
            subprocess.run([
                *shlex.split(os.environ.get('CXX', 'g++')), '-std=c++20', '-O2', '-Wall', '-Wextra',
                '-Werror', '-fsanitize=undefined', '-fno-sanitize-recover=all', '-I' + str(ROOT / 'native'),
                '-I' + str(ROOT / 'upstream/runtime/core/runtime/include'),
                ROOT / 'tests/audio/native_installed_stream_cpu.cpp', '-o', fixture,
            ], check=True, timeout=60)
            install = [*script, '--source', archive, '--output', bank]
            before = archive.stat()
            receipt = json.loads(subprocess.check_output(install, timeout=60))
            verified = json.loads(subprocess.check_output([*script, '--validate', bank], timeout=60))
            self.assertEqual(receipt, verified)
            self.assertEqual(receipt['members'], 121)
            self.assertEqual(len(list(bank.iterdir())), 123)
            refused = subprocess.run(install, capture_output=True, text=True, timeout=60)
            self.assertEqual(refused.returncode, 2)
            self.assertIn('output already exists', refused.stderr)
            subprocess.run([fixture, archive, bank], check=True, timeout=60)
            after = archive.stat()
            self.assertEqual((before.st_size, before.st_mtime_ns), (after.st_size, after.st_mtime_ns))
