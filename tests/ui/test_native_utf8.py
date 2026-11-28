"""Shared decoder and actual caption intake; no game assets or GPU required."""
from pathlib import Path
import os
import shlex
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]

class NativeUtf8(unittest.TestCase):
    def test_decoder_and_caption_consumer(self):
        with tempfile.TemporaryDirectory() as directory:
            for name in ('native_utf8_cpu', 'native_label_utf8_cpu', 'native_quickmenu_utf8_cpu'):
                binary=Path(directory)/name
                subprocess.run([*shlex.split(os.environ.get('CXX','g++')), '-std=c++20', '-O1',
                    '-ffunction-sections','-fdata-sections','-Wl,--gc-sections',
                    '-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie',
                    '-I'+str(ROOT/'native'),'-I'+str(ROOT/'upstream/runtime/runtime/include'),str(ROOT/'tests'/f'{name}.cpp'),
                    '-o',str(binary)],check=True,timeout=90)
                env=dict(os.environ);env['ASAN_OPTIONS']=env.get('ASAN_OPTIONS','')+':detect_leaks=0'
                subprocess.run([str(binary)],check=True,timeout=15,env=env)

    def test_canonical_source(self):
        self.assertTrue((ROOT/'native/at1_utf8.hpp').is_file())
        self.assertFalse((ROOT/'upstream/runtime/runtime/include/at1_utf8.hpp').exists())
        self.assertFalse((ROOT/'upstream/runtime/runtime/src/at1_texture_labels.cpp').exists())

if __name__=='__main__':
    unittest.main()
