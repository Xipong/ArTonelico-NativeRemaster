"""Run the actual native label consumer with controlled EE/UI boundaries."""
from dataclasses import replace
import os
from tempfile import TemporaryDirectory
import unittest
from ui_component import NativeTestCase, ROOT, text_program, ui_text_sources, run_native


class NativeLabelEditsCPU(NativeTestCase):
    program = text_program('ui/native_label_edits_cpu', *ui_text_sources(ROOT),
                           'native/at1_story_controls.cpp', sanitize=False, timeout=120)
    if os.name == 'nt':
        # Import only the label path before COFF resolves unrelated story hooks.
        program = replace(program, compiler='clang++', llvm_entry=program.sources[0],
                          sources=(*program.sources[1:], 'native/at1_font_raster.cpp'),
                          link=('-lgdi32',))

    def test_native_host_label_overrides(self):
        with TemporaryDirectory() as profile:
            run_native(self.executable, cwd=profile)


if __name__ == '__main__':
    unittest.main()
