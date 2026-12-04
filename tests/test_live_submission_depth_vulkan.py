"""Native submission and exact capture preserve payload through the bounded timeline policy."""
import os
from pathlib import Path
import re
import subprocess

import pytest

from rendering.presentation.test_gpu_present_ack import scope


def test_live_submission_budget(tmp_path):
    sdk_root = os.environ.get('AT1_LINUX_VULKAN_ROOT')
    if not sdk_root:
        pytest.skip('set AT1_LINUX_VULKAN_ROOT to the direct HAL fixture SDK for headless Vulkan')
    sdk = Path(sdk_root).resolve()
    lib = (sdk / 'lib/libat1_vulkan_hal.so').resolve(strict=True)
    tests = Path(__file__).resolve().parent
    root = tests.parent
    runtime = Path(os.environ.get('AT1_RUNTIME_ROOT', root / 'upstream/runtime'))
    source = (runtime / 'runtime/src/render/gpu/gpu.cpp').read_text()
    policy = scope(source, 'struct LiveSubmissions {')
    (tmp_path / 'live_submission_policy.hpp').write_text(policy + ' g_live_submissions;\n')
    runtime_dir = tmp_path / 'runtime'
    runtime_dir.mkdir(mode=0o700)
    env = {**os.environ, 'XDG_RUNTIME_DIR': str(runtime_dir), 'XDG_CACHE_HOME': str(tmp_path / 'cache')}
    binary = tmp_path / 'live-depth'
    subprocess.run([os.environ.get('CXX', 'clang++'), '-std=c++20', '-O2', '-Wall', '-Wextra',
                    '-Werror', '-I', sdk / 'include', '-I', tmp_path,
                    tests / 'live_submission_depth_vulkan.cpp', f'-Wl,-rpath,{lib.parent}',
                    lib, '-pthread', '-o', binary], check=True, timeout=60)
    result = subprocess.run([binary], check=True, timeout=30, capture_output=True, text=True, env=env)
    print(result.stdout + result.stderr)
    proof = re.search(r'PASS depth=2 digest=([0-9a-f]+) peak=(\d+) waits=\d+ partial=\d+ optional=6', result.stdout)
    assert proof and 1 <= int(proof[2]) <= 2
