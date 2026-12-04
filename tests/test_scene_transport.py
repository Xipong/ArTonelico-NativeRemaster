"""Owned native scene messages over the SPSC render queue (CPU only)."""
import os
from pathlib import Path
import subprocess


ROOT = Path(__file__).resolve().parents[1]
RUNTIME = ROOT / 'upstream/runtime'


def test_scene_transport_cpu(tmp_path):
    run_cpu(tmp_path, 'scene_transport_cpu')


def test_required_world_stream_credits_and_order(tmp_path):
    run_cpu(tmp_path, 'world_stream_cpu')


def run_cpu(tmp_path, fixture):
    out = tmp_path / fixture
    gs = RUNTIME / 'runtime/src/render'
    subprocess.run([
        os.environ.get('CXX', 'clang++'), '-std=c++20', '-O2', '-Wall', '-Wextra', '-Werror',
        '-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-pthread',
        '-I', RUNTIME / 'engine/include', '-I', RUNTIME / 'runtime/include',
        '-I', RUNTIME / 'host',
        '-I', ROOT / 'native', '-I', ROOT / 'upstream/runtime/engine/vulkan/include', '-I', gs, '-I', gs.parent,
        ROOT / f'tests/{fixture}.cpp', gs / 'queue.cpp', '-o', out,
    ], check=True, timeout=45)
    subprocess.run([out], check=True, timeout=20)
