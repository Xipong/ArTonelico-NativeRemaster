"""Actual caption layout with synthetic glyphs; not a game or GPU visual check."""
from pathlib import Path
import os
import subprocess
import tempfile
ROOT = Path(__file__).resolve().parents[1]
def test_caption_fractional_pen():
    with tempfile.TemporaryDirectory() as folder:
        exe = Path(folder) / 'caption-pen'
        subprocess.run(['g++', '-std=c++20', '-O1', '-g', '-Wall', '-Wextra', '-Werror',
                        '-ffunction-sections', '-fdata-sections', '-Wl,--gc-sections',
                        '-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-no-pie',
                        '-I'+str(ROOT/'native'), '-I'+str(ROOT/'upstream/runtime/runtime/include'),
                        str(ROOT/'tests/caption_pen_cpu.cpp'), '-o', str(exe)], check=True)
        subprocess.run([str(exe)], check=True, env=dict(os.environ, ASAN_OPTIONS='detect_leaks=0:halt_on_error=1'))
if __name__ == '__main__':
    test_caption_fractional_pen()
