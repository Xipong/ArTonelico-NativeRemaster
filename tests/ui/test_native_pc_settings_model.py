"""Independent settings view model and the actual source-bound decorator."""
from pathlib import Path
import os
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from native_fixture_build import NativeProgram, NativeTestCase, SANITIZERS, SECTIONS, native_case


class NativePcSettingsModel(NativeTestCase):
    program = tuple(NativeProgram(
        (f'tests/native_pc_settings_{name}_cpu.cpp',),
        includes=('upstream/runtime/runtime/include', 'upstream/runtime/engine/include', 'native', 'upstream/runtime/host'),
        flags=('-O1', *SECTIONS, *SANITIZERS), link=('-Wl,--gc-sections',), compiler='g++', timeout=90,
    ) for name in ('model', 'adapter'))
    environment = {'ASAN_OPTIONS': os.environ.get('ASAN_OPTIONS', '') + ':detect_leaks=0'}
    test_model_and_actual_adapter = native_case(timeout=15)


if __name__ == '__main__':
    unittest.main()
