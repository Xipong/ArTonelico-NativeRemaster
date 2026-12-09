"""Exercise the SDL joycon pair consumer path."""
from pathlib import Path
import tempfile
import unittest

import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from sdl_host_build import run_keymap_fixture

ROOT = Path(__file__).resolve().parents[2]


class JoyConPairConsumer(unittest.TestCase):
    def test_sdl_host_lifetime(self):
        with tempfile.TemporaryDirectory() as directory:
            window = (ROOT / "upstream/runtime/host/window.cpp").read_text()
            (Path(directory) / "joycon-host.inc").write_text(
                window[window.index("enum Button :"):window.index("at1_host_input::Activity g_input_activity")] +
                window[window.index("void controller_button_event("):window.index("// --- PS2_PAD_SCRIPT")] +
                window[window.index("void drain_native_actions() {"):window.index("// Keys, buttons and the mouse for the menu.")])
            run_keymap_fixture(ROOT / "tests/input/joycon_pair_consumer.cpp", directory)



if __name__ == "__main__":
    unittest.main()
