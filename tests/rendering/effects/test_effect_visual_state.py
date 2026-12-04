"""Per-effect owners evaluate one game time on arbitrary output grids."""
import os
from pathlib import Path
import shlex
import subprocess

ROOT = Path(__file__).resolve().parents[3]


def test_effect_visual_state(tmp_path):
    binary = tmp_path / 'effect-visual-state'
    subprocess.run([
        *shlex.split(os.environ.get('CXX', 'c++')), '-std=c++20', '-O2',
        '-Wall', '-Wextra', '-Werror', '-ffp-contract=off',
        '-fsanitize=undefined', '-fno-sanitize-recover=all',
        '-I', str(ROOT / 'upstream/runtime/engine/vulkan/include'),
        '-I', str(ROOT / 'upstream/runtime/engine/include'),
        '-I', str(ROOT / 'upstream/runtime/runtime/include'),
        str(Path(__file__).with_name('effect_visual_state.cpp')), '-o', str(binary),
    ], check=True, timeout=45)
    subprocess.run([str(binary)], check=True, timeout=10)
