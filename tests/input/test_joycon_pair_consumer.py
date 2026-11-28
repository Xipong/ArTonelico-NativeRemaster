"""Compile the production SDL host policies without a game or GUI desktop.

SDL2_INCLUDE_DIR may point at official SDL2 headers when sdl2-config is absent.
SDL2_LIBRARY may select the installed shared library in that case.
"""
import os
from pathlib import Path
import shlex
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]


class JoyConPairConsumer(unittest.TestCase):
    def test_sdl_host_lifetime(self):
        compiler = os.environ.get("CXX") or shutil.which("c++")
        if not compiler:
            self.skipTest("C++20 compiler unavailable")
        if os.environ.get("SDL2_INCLUDE_DIR"):
            flags = ["-I" + os.environ["SDL2_INCLUDE_DIR"]]
            libs = [os.environ.get("SDL2_LIBRARY", "-lSDL2")]
        elif shutil.which("sdl2-config"):
            flags = shlex.split(subprocess.check_output(["sdl2-config", "--cflags"], text=True))
            libs = shlex.split(subprocess.check_output(["sdl2-config", "--libs"], text=True))
        else:
            self.skipTest("SDL2 development headers unavailable")
        with tempfile.TemporaryDirectory() as directory:
            binary = str(Path(directory) / "joycon-pair-consumer")
            window = (ROOT / "upstream/runtime/host/window.cpp").read_text()
            (Path(directory) / "joycon-host.inc").write_text(
                window[window.index("enum Button :"):window.index("at1_host_input::Activity g_input_activity")] +
                window[window.index("void controller_button_event("):window.index("// --- PS2_PAD_SCRIPT")] +
                window[window.index("void drain_native_actions() {"):window.index("// Keys, buttons and the mouse for the menu.")])
            sink = window.index("    g_desktop.set_event_sink(")
            (Path(directory) / "joycon-desktop-sink.inc").write_text(
                window[sink:window.index("    const bool focused=", sink)])
            subprocess.run([compiler, "-std=c++20", "-O2", *flags,
                            "-I" + str(ROOT / "upstream/runtime/host"), "-I" + directory,
                            "-I" + str(ROOT / "native"),
                            "-I" + str(ROOT / "upstream/runtime/runtime/include"),
                            str(ROOT / "tests/input/joycon_pair_consumer.cpp"),
                            str(ROOT / "upstream/runtime/host/keymap.cpp"),
                            *libs, "-o", binary], check=True)
            subprocess.run([binary], check=True, timeout=30)



if __name__ == "__main__":
    unittest.main()
