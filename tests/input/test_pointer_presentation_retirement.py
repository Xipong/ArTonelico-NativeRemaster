"""Only the currently displayed, complete UI geometry can authorize a click."""
from pathlib import Path
import os
import shlex
import subprocess

ROOT = Path(__file__).resolve().parents[2]


def test_pointer_presentation_retirement(tmp_path):
    binary = tmp_path / 'retirement'
    subprocess.run([*shlex.split(os.environ.get('CXX', 'g++')), '-std=c++20', '-O1',
                    '-Wall', '-Wextra', '-Werror', '-pthread',
                    '-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-no-pie',
                    '-I' + str(ROOT / 'native'),
                    '-I' + str(ROOT / 'upstream/runtime/host'),
                    '-I' + str(ROOT / 'upstream/runtime/runtime/include'),
                    str(ROOT / 'tests/input/pointer_presentation_retirement.cpp'),
                    '-o', str(binary)], check=True, timeout=90)
    result = subprocess.run([str(binary)], capture_output=True, text=True, timeout=30,
                            env={**os.environ, 'ASAN_OPTIONS': 'detect_leaks=0'})
    assert result.returncode == 0, result.stdout + result.stderr
