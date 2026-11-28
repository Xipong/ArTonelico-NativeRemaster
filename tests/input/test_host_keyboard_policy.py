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


class HostKeyboardPolicy(unittest.TestCase):
    def test_semantic_keyboard(self):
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
            binary = str(Path(directory) / "host-keyboard-policy")
            window = (ROOT / "upstream/runtime/host/window.cpp").read_text()
            start = window.index("bool is_help_key(SDL_Scancode k)")
            end = window.index("// Event-owned position", start)
            (Path(directory) / "host_menu_keys.inc").write_text(window[start:end])
            subprocess.run([compiler, "-std=c++20", "-O2", *flags,
                            "-I" + directory,
                            "-I" + str(ROOT / "upstream/runtime/host"),
                            "-I" + str(ROOT / "native"),
                            "-I" + str(ROOT / "upstream/runtime/runtime/include"),
                            str(ROOT / "tests/input/host_keyboard_policy.cpp"),
                            str(ROOT / "upstream/runtime/host/keymap.cpp"),
                            *libs, "-o", binary], check=True)
            subprocess.run([binary], check=True, timeout=30)

    def test_window_uses_the_tested_guards(self):
        window = (ROOT / "upstream/runtime/host/window.cpp").read_text()
        self.assertIn("keyboard_policy::command(g_keys,k,e.key.repeat!=0)", window)
        self.assertEqual(window.count("keyboard_policy::host_keydown(e, SDL_GetWindowID(g_window), g_desktop.focused())"), 2)
        self.assertIn("g_menu.stop_capture();g_key_note=\"Focus lost: binding unchanged.\"", window)
        self.assertIn("v.confirm_key=keyboard_policy::label", window)
        self.assertIn("v.cancel_key=keyboard_policy::label", window)
        # The atomic key-file writer now owns default creation; verify the
        # producer/consumer pair instead of the retired direct text assignment.
        loader = window[window.index("void load_keys() {"):window.index("// when the window gets the focus back")]
        self.assertIn("const auto defaults=keymap::default_file_text();", loader)
        self.assertIn("keymap_file::commit(path,snapshot,defaults);", loader)
        self.assertIn("keymap::Config config = keymap::defaults();", loader)


if __name__ == "__main__":
    unittest.main()
