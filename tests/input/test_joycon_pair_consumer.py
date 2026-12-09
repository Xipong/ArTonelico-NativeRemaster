"""Exercise the SDL joycon pair consumer path."""
from pathlib import Path
import tempfile
import unittest

import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from sdl_host_build import run_keymap_fixture, source_function

ROOT = Path(__file__).resolve().parents[2]


class JoyConPairConsumer(unittest.TestCase):
    def test_sdl_host_lifetime(self):
        with tempfile.TemporaryDirectory() as directory:
            owners = ROOT / "upstream/runtime/host/window"
            source = (owners / "input.cpp").read_text()
            state = (owners / "controls_internal.hpp").read_text()
            enum = state[state.index("enum Button :"):state.index("extern at1_host_input::Activity")]
            (Path(directory) / "joycon-host.inc").write_text(
                enum + source_function(source, "void controller_button_event(") +
                source_function(source, "void drain_native_actions() {"))
            run_keymap_fixture(ROOT / "tests/input/joycon_pair_consumer.cpp", directory)



if __name__ == "__main__":
    unittest.main()
