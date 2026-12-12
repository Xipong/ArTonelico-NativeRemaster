"""System PC-page composition and input in the original game scene."""
from pathlib import Path
import os
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from native_fixture_build import NativeProgram, SANITIZERS, SECTIONS, WARNINGS, run_native
from native_input_link_profiles import PC_MOUSE_LINK_MODULES


class NativePcWindow(unittest.TestCase):
    def run_window(self, source, *, coordinator=False):
        sdl = coordinator and os.environ.get("AT1_PC_WINDOW_SDL") == "1"
        sources = ['tests/ui/' + source]
        includes = ['native', 'upstream/runtime/runtime/include', 'upstream/runtime/host']
        flags = ['-O1', '-g', *WARNINGS, '-Wno-misleading-indentation', '-Wno-error=deprecated-declarations',
                 *SECTIONS, '-Wl,--gc-sections', *SANITIZERS, '-pthread']
        if coordinator:
            sources.extend(f'native/{name}.cpp' for name in PC_MOUSE_LINK_MODULES)
            includes.append('upstream/runtime/engine/include')
        if sdl:
            sources.append('upstream/runtime/host/keymap.cpp')
            flags.append('-DAT1_PC_WINDOW_SDL')
        program = NativeProgram(tuple(sources), tuple(includes), tuple(flags), compiler='g++',
                                sdl=sdl, timeout=180 if coordinator else 120)
        with tempfile.TemporaryDirectory() as directory:
            binary = program.build(Path(directory) / "native-pc-window")
            run_native(binary, environment={"ASAN_OPTIONS": "detect_leaks=0"})

    def test_source_scene_coordinator_and_deferred_ack(self):
        self.run_window('native_pc_window_coordinator_cpu.cpp', coordinator=True)

    def test_retail_chrome_glyph_canvas_and_source_hit_bounds(self):
        self.run_window('native_pc_window_cpu.cpp')


if __name__ == "__main__":
    unittest.main()
