"""Read back ordered Vulkan transfers while reusing their upload source."""
import os
from pathlib import Path
import shlex
import subprocess

import pytest

def test_submitted_frames_preserve_their_payload(tmp_path):
    sdk_root = os.environ.get('AT1_LINUX_VULKAN_ROOT')
    if not sdk_root:
        pytest.skip('set AT1_LINUX_VULKAN_ROOT to the Vulkan renderer fixture SDK for headless Vulkan')
    sdk = Path(sdk_root).resolve()
    lib = (sdk / 'lib/libat1_vulkan.so').resolve(strict=True)
    tests = Path(__file__).resolve().parent
    runtime_dir = tmp_path / 'runtime'
    runtime_dir.mkdir(mode=0o700)
    env = {**os.environ, 'XDG_RUNTIME_DIR': str(runtime_dir), 'XDG_CACHE_HOME': str(tmp_path / 'cache')}
    binary = tmp_path / 'live-depth'
    subprocess.run([*shlex.split(os.environ.get('CXX', 'clang++')), '-std=c++20', '-O2', '-Wall', '-Wextra',
                    '-Werror', '-I', sdk / 'include',
                    tests / 'live_submission_depth_vulkan.cpp', f'-Wl,-rpath,{lib.parent}',
                    lib, '-pthread', '-o', binary], check=True, timeout=60)
    subprocess.run([binary], check=True, timeout=30, env=env)
