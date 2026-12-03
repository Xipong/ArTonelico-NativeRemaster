"""Resident mesh identity, independent retirement and retained-frame leases."""
import os
from pathlib import Path
import shlex
import subprocess

ROOT = Path(__file__).resolve().parents[3]


def test_world_mesh_cache(tmp_path):
    binary = tmp_path / 'world-mesh-cache'
    subprocess.run([
        *shlex.split(os.environ.get('CXX', 'g++')), '-std=c++20', '-O2',
        '-Wall', '-Wextra', '-Werror',
        '-I' + str(ROOT / 'upstream/runtime/runtime/src/render/gpu'),
        str(Path(__file__).with_name('world_mesh_cache_cpu.cpp')), '-o', str(binary),
    ], check=True)
    subprocess.run([binary], check=True)


def test_world_mesh_packing(tmp_path):
    binary = tmp_path / 'world-mesh-packing'
    runtime = ROOT / 'upstream/runtime'
    subprocess.run([
        *shlex.split(os.environ.get('CXX', 'g++')), '-std=c++20', '-O2',
        '-Wall', '-Wextra', '-Werror', '-pthread',
        '-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-no-pie',
        '-I' + str(runtime / 'runtime/src/render/gpu'),
        '-I' + str(runtime / 'runtime/include'),
        '-I' + str(runtime / 'engine/include'),
        str(Path(__file__).with_name('world_mesh_packing_cpu.cpp')), '-o', str(binary),
    ], check=True, timeout=60)
    subprocess.run([binary], check=True, timeout=30)
