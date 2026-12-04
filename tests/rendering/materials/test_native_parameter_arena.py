"""Mapped immutable parameters preserve values, atom ownership and retained allocation lifetime."""
import os
from pathlib import Path
import shlex
import subprocess

ROOT = Path(__file__).resolve().parents[3]


def test_immutable_parameter_pages(tmp_path):
    binary = tmp_path / 'native-parameter-arena'
    subprocess.run([
        *shlex.split(os.environ.get('CXX', 'g++')), '-std=c++20', '-O2',
        '-Wall', '-Wextra', '-Werror',
        '-I' + str(ROOT / 'upstream/runtime/runtime/src/render/gpu'),
        '-I' + str(ROOT / 'native/hal/include'),
        str(Path(__file__).with_name('native_parameter_arena_cpu.cpp')),
        '-o', str(binary),
    ], check=True)
    result = subprocess.run([binary], text=True, capture_output=True)
    assert result.returncode == 0, result.stdout + result.stderr
    assert result.stdout.count('retained bytes exact') == 15
    assert result.stdout.count('GPU outputs remain device-owned') == 3
