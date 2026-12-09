"""Exercise the SDL wheel binding consumer path."""
from pathlib import Path
import tempfile
import unittest

import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from sdl_host_build import run_keymap_fixture

ROOT = Path(__file__).resolve().parents[2]


class WheelBindingConsumer(unittest.TestCase):
    def test_sdl_host_lifetime(self):
        with tempfile.TemporaryDirectory() as directory:
            source = (ROOT / "upstream/runtime/host/window.cpp").read_text()
            start = source.index("bool capture_event(const SDL_Event &e)")
            brace = source.index("{", start)
            depth = 1
            end = brace + 1
            while depth:
                depth += (source[end] == "{") - (source[end] == "}")
                end += 1
            (Path(directory) / "capture_event.inc").write_text(source[start:end])
            run_keymap_fixture(ROOT / "tests/input/wheel_binding_consumer.cpp", directory)



if __name__ == "__main__":
    unittest.main()
