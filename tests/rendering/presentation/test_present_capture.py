"""Offscreen Vulkan execution of the production native-present capture lifecycle."""
from pathlib import Path

import pytest

from native_fixture_build import WARNINGS, run_native, runtime_core
from vulkan_fixture import ROOT, build_linux_fixture, linux_run_env, sdk_root


def test_capture_request_lifecycle(tmp_path):
    sdk = sdk_root()
    if not (sdk / 'lib/libat1_vulkan.so').is_file():
        pytest.skip('requires the native Vulkan fixture SDK')
    runtime = ROOT / 'upstream/runtime/runtime'
    binary = build_linux_fixture(
        tmp_path / 'present-capture', sdk,
        (Path(__file__).with_name('present_capture_offscreen.cpp'), runtime_core() / 'runtime/src/os.cpp'),
        includes=(runtime / 'src', runtime / 'include', runtime.parent / 'engine/include'),
        flags=WARNINGS)
    run_native(binary, tmp_path, timeout=20, expect=('PASS requested capture lifecycle',),
               environment=linux_run_env(tmp_path / 'runtime', tmp_path / 'cache'))
