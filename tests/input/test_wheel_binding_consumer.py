"""Exercise the SDL wheel binding consumer path."""
from pathlib import Path
import tempfile
import unittest

import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from sdl_host_build import run_keymap_fixture, source_function

ROOT = Path(__file__).resolve().parents[2]


class WheelBindingConsumer(unittest.TestCase):
    def test_sdl_host_lifetime(self):
        with tempfile.TemporaryDirectory() as directory:
            owners = ROOT / "upstream/runtime/host/window"
            menu = (owners / "quick_menu.cpp").read_text()
            bindings = (owners / "bindings.cpp").read_text()
            functions = [source_function(bindings, signature) for signature in
                         ("bool controller_input(", "int binding_input(", "bool binding_cancelled(")]
            functions.append(source_function(menu, "bool capture_event("))
            (Path(directory) / "capture_event.inc").write_text("\n".join(functions))
            run_keymap_fixture(ROOT / "tests/input/wheel_binding_consumer.cpp", directory)



if __name__ == "__main__":
    unittest.main()
