"""Synthetic public fixtures only; no copyrighted game/music input."""
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest
ROOT=Path(__file__).resolve().parents[1]
@unittest.skipUnless(shutil.which('g++'), 'C++20 compiler unavailable')
class LosslessMusicTest(unittest.TestCase):
    def test_streaming_source(self):
        runtime=ROOT/'upstream/runtime/runtime/src/iop'
        with tempfile.TemporaryDirectory() as tmp:
            binary=Path(tmp)/'source'
            subprocess.run(['g++','-std=c++20','-O1','-Wall','-Wextra','-Werror',
                '-fsanitize=undefined','-fno-sanitize-recover=all','-I',str(runtime),
                str(runtime/'native_lossless_music.cpp'),str(ROOT/'tests/native_lossless_music_cpu.cpp'),
                '-o',str(binary)],check=True,timeout=60)
            subprocess.run([str(binary),str(Path(tmp)/'synthetic.wav')],check=True,timeout=10)
if __name__=='__main__': unittest.main()
