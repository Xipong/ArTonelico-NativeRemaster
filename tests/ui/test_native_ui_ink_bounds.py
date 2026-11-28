"""Packed high-glyph ink bounds preserve the pixel-by-pixel admission proof."""
from pathlib import Path
import os
import subprocess
ROOT = Path(__file__).resolve().parents[2]
def test_exact_ink_bounds(tmp_path):
    exe = tmp_path / 'ink-bounds'
    subprocess.run(['g++', '-std=c++20', '-O1', '-g', '-Wall', '-Wextra', '-Werror',
                    '-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-no-pie',
                    '-I'+str(ROOT/'native'), str(ROOT/'tests/ui/native_ui_ink_bounds_cpu.cpp'),
                    '-o', str(exe)], check=True)
    subprocess.run([str(exe)], check=True, env=dict(os.environ, ASAN_OPTIONS='detect_leaks=0:halt_on_error=1'))

def test_byte_identical_spatial_buckets(tmp_path):
    exe = tmp_path / 'glyph-buckets'
    subprocess.run(['g++', '-std=c++20', '-O1', '-g', '-Wall', '-Wextra', '-Werror',
                    '-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-no-pie',
                    '-I'+str(ROOT/'native'), str(ROOT/'tests/ui/native_ui_glyph_buckets_cpu.cpp'),
                    '-o', str(exe)], check=True)
    subprocess.run([str(exe)], check=True, env=dict(os.environ, ASAN_OPTIONS='detect_leaks=0:halt_on_error=1'))
