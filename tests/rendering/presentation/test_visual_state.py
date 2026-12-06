"""Semantic owners evaluate one game time independently of output cadence."""
import os
from pathlib import Path
import shlex
import subprocess

ROOT = Path(__file__).resolve().parents[3]


def test_visual_owner_time_and_lifetime(tmp_path):
    binary = tmp_path / 'visual-state'
    subprocess.run([
        *shlex.split(os.environ.get('CXX', 'c++')), '-std=c++20', '-O2', '-pthread',
        '-Wall', '-Wextra', '-Werror', '-ffp-contract=off',
        '-fsanitize=undefined', '-fno-sanitize-recover=all',
        '-I', str(ROOT / 'upstream/runtime/runtime/include'),
        '-I', str(ROOT / 'upstream/runtime/host'),
        str(ROOT / 'tests/rendering/presentation/visual_state.cpp'), '-o', str(binary),
    ], check=True, timeout=60)
    subprocess.run([str(binary)], check=True, timeout=10)
