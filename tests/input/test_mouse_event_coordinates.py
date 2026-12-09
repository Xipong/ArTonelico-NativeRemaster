"""Exercise the SDL mouse event coordinates path."""
from pathlib import Path
import tempfile
import unittest

import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from sdl_host_build import run_keymap_fixture

ROOT = Path(__file__).resolve().parents[2]


class MouseEventCoordinates(unittest.TestCase):
    def test_sdl_host_lifetime(self):
        with tempfile.TemporaryDirectory() as directory:
            run_keymap_fixture(ROOT / "tests/input/mouse_event_coordinates.cpp", directory)



if __name__ == "__main__":
    unittest.main()
