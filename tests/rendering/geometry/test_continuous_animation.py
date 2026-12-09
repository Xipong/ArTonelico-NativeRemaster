"""Authored curves at nonintegral visual times, independent of EE frequency."""

import os
from pathlib import Path
import subprocess

ROOT = Path(__file__).resolve().parents[3]


def test_authored_animation_at_arbitrary_output_rates(tmp_path):
    binary = tmp_path / 'continuous-animation'
    subprocess.run([
        os.environ.get('AT1_VISIBILITY_CXX', 'g++'), '-std=c++20', '-mavx2', '-pthread',
        '-O2', '-Wall', '-Wextra', '-Werror', '-Wno-misleading-indentation',
        '-I' + str(ROOT / 'native'),
        '-I' + str(ROOT / 'upstream/runtime/runtime/include'),
        '-I' + str(ROOT / 'upstream/runtime/engine/include'),
        str(Path(__file__).with_name('continuous_animation_cpu.cpp')), '-o', str(binary),
    ], check=True)
    subprocess.run([str(binary)], check=True, timeout=60)
