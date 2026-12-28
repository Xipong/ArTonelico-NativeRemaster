"""Mapped immutable parameters preserve values, atom ownership and retained allocation lifetime."""
import os
from pathlib import Path

import pytest

from native_fixture_build import NativeProgram, ROOT, WARNINGS, run_native


def test_immutable_parameter_pages(tmp_path):
    sdk = Path(os.environ.get('AT1_LINUX_VULKAN_ROOT', ROOT/'build/vulkan-sdk'))
    lib = sdk/'lib/libat1_vulkan.so'
    if not lib.is_file():
        pytest.skip('requires the native Vulkan fixture SDK')
    binary = NativeProgram(
        (Path(__file__).with_name('native_parameter_arena_vulkan.cpp'),),
        includes=('upstream/runtime/runtime/src/render/gpu', 'upstream/runtime/core/engine/vulkan/include'),
        flags=('-O2', *WARNINGS), link=(lib, f'-Wl,-rpath,{lib.parent}'), compiler='g++', timeout=None,
    ).build(tmp_path / 'native-parameter-arena')
    run_native(binary, timeout=None)
