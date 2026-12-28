"""Exercise the production SDL audio pipe and its window adapter."""
from pathlib import Path
import subprocess
import tempfile
import unittest

P = Path(__file__).resolve().parents[2]
import sys
sys.path.insert(0, str(P / 'tests'))

class MusicClock(unittest.TestCase):

    def test_actual_pipe_and_window_adapter(self):
        from sdl_host_build import build, RUNTIME
        with tempfile.TemporaryDirectory() as folder:
            exe = Path(folder)/'clock'
            build(exe, Path(__file__).with_name('native_music_clock_pipe.cpp'), RUNTIME/'core/host/stretch.cpp', sanitize=True)
            subprocess.run([exe], check=True, timeout=30)


if __name__=='__main__':unittest.main()
