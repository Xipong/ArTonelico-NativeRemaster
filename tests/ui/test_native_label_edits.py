"""Run the actual native label consumer with controlled EE/UI boundaries."""
if __name__ == '__main__':
    import sys
    from pathlib import Path
    sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from tempfile import TemporaryDirectory
from native_fixture_build import NativeProgram, NativeTestCase, ROOT, SECTIONS, run_native
from native_ui_text_build import ui_text_sources


class NativeLabelEditsCPU(NativeTestCase):
    program = NativeProgram(
        ('tests/ui/native_label_edits_cpu.cpp', *ui_text_sources(ROOT)),
        includes=('native', 'upstream/runtime/runtime/include'),
        flags=('-O1', *SECTIONS), link=('-Wl,--gc-sections',), compiler='g++',
    )

    def test_native_host_label_overrides(self):
        self.assertFalse((ROOT / 'upstream/runtime/runtime/src/at1_ui_text.cpp').exists())
        with TemporaryDirectory() as profile:
            run_native(self.executable, cwd=profile)


if __name__ == '__main__':
    import unittest
    unittest.main()
