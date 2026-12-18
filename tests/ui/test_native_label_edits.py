"""Run the actual native label consumer with controlled EE/UI boundaries."""
from tempfile import TemporaryDirectory
import unittest
from ui_component import NativeTestCase, ROOT, painter, run_native


class NativeLabelEditsCPU(NativeTestCase):
    program = painter('native_label_edits', sanitize=False, timeout=120)

    def test_native_host_label_overrides(self):
        self.assertFalse((ROOT / 'upstream/runtime/runtime/src/at1_ui_text.cpp').exists())
        with TemporaryDirectory() as profile:
            run_native(self.executable, cwd=profile)


if __name__ == '__main__':
    unittest.main()
