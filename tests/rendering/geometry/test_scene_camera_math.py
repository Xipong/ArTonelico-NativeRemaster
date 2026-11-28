"""A shared render-time camera keeps rigid rotations and exact source endpoints."""
import os
from pathlib import Path
import shlex
import subprocess

ROOT = Path(__file__).resolve().parents[3]


def test_scene_camera_math(tmp_path):
    binary = tmp_path / 'scene-camera'
    subprocess.run([
        *shlex.split(os.environ.get('CXX', 'c++')), '-std=c++20', '-O2',
        '-Wall', '-Wextra', '-Werror', '-ffp-contract=off',
        '-fsanitize=undefined', '-fno-sanitize-recover=all',
        '-I', str(ROOT / 'upstream/runtime/runtime/include'),
        str(ROOT / 'tests/rendering/geometry/scene_camera_math.cpp'), '-o', str(binary),
    ], check=True, timeout=45)
    subprocess.run([str(binary)], check=True, timeout=10)
