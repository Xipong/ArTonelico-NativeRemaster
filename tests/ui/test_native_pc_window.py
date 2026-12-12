"""System PC-page composition and input in the original game scene."""
import os
from pathlib import Path
import tempfile
import unittest

from ui_component import CORE, DEBUG, ENGINE, GC, HOST, NO_LEAKS, component, run_native
from native_input_link_profiles import PC_MOUSE_LINK_MODULES


class NativePcWindow(unittest.TestCase):
    def run_window(self, name, *, coordinator=False):
        sdl = coordinator and os.environ.get('AT1_PC_WINDOW_SDL') == '1'
        extra = [f'native/{unit}.cpp' for unit in PC_MOUSE_LINK_MODULES] if coordinator else []
        flags = (*DEBUG, '-Wno-misleading-indentation', '-Wno-error=deprecated-declarations', *GC, '-pthread')
        if sdl:
            extra.append('upstream/runtime/host/keymap.cpp')
            flags += ('-DAT1_PC_WINDOW_SDL',)
        includes = (*CORE, HOST, ENGINE) if coordinator else (*CORE, HOST)
        program = component(name, *extra, includes=includes, flags=flags, sdl=sdl, timeout=180 if coordinator else 120)
        with tempfile.TemporaryDirectory() as directory:
            run_native(program.build(Path(directory) / name), environment=NO_LEAKS)

    def test_source_scene_coordinator_and_deferred_ack(self):
        self.run_window('native_pc_window_coordinator', coordinator=True)

    def test_retail_chrome_glyph_canvas_and_source_hit_bounds(self):
        self.run_window('native_pc_window')


if __name__ == '__main__':
    unittest.main()
