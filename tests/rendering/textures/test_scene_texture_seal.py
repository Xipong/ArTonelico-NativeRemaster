"""Production native source retention, including real Vulkan resource lifetime."""
import os
from pathlib import Path
import shlex
import subprocess
import sys

import pytest

ROOT = Path(__file__).resolve().parents[3]


def test_exact_snapshot_coverage(tmp_path):
    binary = tmp_path / 'snapshot-coverage'
    gpu = ROOT / 'upstream/runtime/runtime/src/render/gpu'
    subprocess.run([*shlex.split(os.environ.get('CXX', 'g++')), '-std=c++20', '-Wall', '-Wextra', '-Werror',
                    '-I' + str(gpu), ROOT / 'tests/rendering/textures/native_snapshot_batch_cpu.cpp', '-o', binary],
                   check=True, timeout=45)
    subprocess.run([binary], check=True, timeout=10)


def test_immutable_scene_texture(tmp_path):
    if not os.environ.get('AT1_LINUX_VULKAN_ROOT'):
        pytest.skip('set AT1_LINUX_VULKAN_ROOT for the pinned native Vulkan SDK')
    result = subprocess.run([sys.executable, ROOT/'tests/run_scene_texture_seal_vulkan.py'],
                            env={**os.environ, 'AGENT_OBJ_DIR': str(tmp_path)},
                            text=True, capture_output=True, timeout=300)
    # The runner checks all fixture exits and rejects unexpected Vulkan validation
    # errors. The fixture itself checks pixels, depth behavior and draw order.
    assert result.returncode == 0, result.stdout + result.stderr
