"""Native source-owned capture and real SDL events."""
from pathlib import Path
import tempfile
import unittest
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from native_fixture_build import NativeProgram, run_native


class PointerDrag(unittest.TestCase):
    def run_fixture(self, *sources, sdl=False):
        program = NativeProgram(sources, ('upstream/runtime/host', 'upstream/runtime/runtime/include', 'native'),
                                ('-O1', '-g', '-pthread'), compiler='g++', sdl=sdl,
                                sanitize_env='AT1_SYSTEM_MENU_SANITIZE', timeout=90)
        with tempfile.TemporaryDirectory() as directory:
            run_native(program.build(Path(directory)/'drag'))

    def test_transport(self):
        self.run_fixture('tests/native_pointer_drag.cpp')

    def test_sdl(self):
        self.run_fixture('tests/host_pointer_drag.cpp', 'upstream/runtime/host/keymap.cpp', sdl=True)


if __name__ == '__main__':
    unittest.main()
