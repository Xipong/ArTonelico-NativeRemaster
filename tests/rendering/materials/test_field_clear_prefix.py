"""The ordered World field arena zeroes only what it makes addressable."""
import os
from pathlib import Path
import shlex
import subprocess

ROOT = Path(__file__).resolve().parents[3]


def test_field_arena_prefix_plan(tmp_path):
    binary = tmp_path / 'field-clear-prefix'
    subprocess.run([
        *shlex.split(os.environ.get('CXX', 'g++')), '-std=c++20', '-O2',
        '-Wall', '-Wextra', '-Werror',
        '-I' + str(ROOT / 'upstream/runtime/runtime/src/render/gpu'),
        str(Path(__file__).with_name('field_clear_prefix_cpu.cpp')),
        '-o', str(binary),
    ], check=True)
    result = subprocess.run([binary], text=True, capture_output=True)
    assert result.returncode == 0, result.stdout + result.stderr
    assert 'field arena prefix plan is exact' in result.stdout
