"""Run the actual native label consumer with controlled EE/UI boundaries."""
from tempfile import TemporaryDirectory
import unittest
from ui_component import NativeTestCase, ROOT, text_program, ui_text_sources, run_native


class NativeLabelEditsCPU(NativeTestCase):
    program = text_program('ui/native_label_edits_cpu', *ui_text_sources(ROOT),
                           'native/at1_story_controls.cpp', sanitize=False, timeout=120)

    def test_native_host_label_overrides(self):
        self.assertFalse((ROOT / 'upstream/runtime/runtime/src/at1_ui_text.cpp').exists())
        with TemporaryDirectory() as profile:
            run_native(self.executable, cwd=profile)


if __name__ == '__main__':
    unittest.main()
