"""World field arena initialization costs only the admitted footprint."""
import os
from pathlib import Path
import shlex
import subprocess

ROOT = Path(__file__).resolve().parents[3]


def test_field_clear_high_water(tmp_path):
    binary = tmp_path / 'field-clear-high-water'
    subprocess.run([
        *shlex.split(os.environ.get('CXX', 'g++')), '-std=c++20', '-O2',
        '-Wall', '-Wextra', '-Werror',
        '-I' + str(ROOT / 'upstream/runtime/runtime/src/render/gpu'),
        str(Path(__file__).with_name('field_clear_high_water_cpu.cpp')),
        '-o', str(binary),
    ], check=True)
    result = subprocess.run([binary], text=True, capture_output=True)
    assert result.returncode == 0, result.stdout + result.stderr
    assert result.stdout.count('exact') == 2
    assert 'wrapped tags stay inside the cleared prefix' in result.stdout
    assert 'exhausted arena needs no further clears' in result.stdout
