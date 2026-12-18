"""Native PC page and code-driven SDL mouse route to the host transaction."""
from pathlib import Path
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from native_fixture_build import NativeProgram, NativeTestCase, native_case, SECTIONS, WARNINGS
from native_input_link_profiles import PC_MOUSE_LINK_MODULES


class NativePcMouse(NativeTestCase):
    program = NativeProgram(
        ('tests/input/native_pc_mouse_cpu.cpp', *(f'native/{name}.cpp' for name in PC_MOUSE_LINK_MODULES),
         'upstream/runtime/host/keymap.cpp'),
        ('native', 'upstream/runtime/runtime/include', 'upstream/runtime/engine/include', 'upstream/runtime/host'),
        ('-O1', '-g', *WARNINGS, '-Wno-misleading-indentation', *SECTIONS, '-Wl,--gc-sections', '-pthread'),
        compiler='g++', sanitize_env='AT1_PC_MOUSE_SANITIZE', sdl=True, timeout=180)
    test_presented_pc_row_consumer = native_case()


if __name__ == "__main__":
    unittest.main()
