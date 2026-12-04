"""Mapped immutable parameters preserve values, atom ownership and retained allocation lifetime."""
import os
from pathlib import Path
import shlex
import subprocess

import pytest

ROOT = Path(__file__).resolve().parents[3]


def test_immutable_parameter_pages(tmp_path):
    sdk = Path(os.environ.get('AT1_LINUX_VULKAN_ROOT', ROOT/'build/vulkan-sdk'))
    lib = sdk/'lib/libat1_vulkan.so'
    if not lib.is_file():
        pytest.skip('requires the native Vulkan fixture SDK')
    binary = tmp_path / 'native-parameter-arena'
    subprocess.run([
        *shlex.split(os.environ.get('CXX', 'g++')), '-std=c++20', '-O2',
        '-Wall', '-Wextra', '-Werror',
        '-I' + str(ROOT / 'upstream/runtime/runtime/src/render/gpu'),
        '-I' + str(ROOT / 'upstream/runtime/engine/vulkan/include'),
        str(Path(__file__).with_name('native_parameter_arena_vulkan.cpp')),
        str(lib), f'-Wl,-rpath,{lib.parent}', '-o', str(binary),
    ], check=True)
    result = subprocess.run([binary], text=True, capture_output=True)
    assert result.returncode == 0, result.stdout + result.stderr
