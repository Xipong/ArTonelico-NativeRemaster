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

ROOT = Path(__file__).resolve().parents[1]


class HostInputLifecycle(unittest.TestCase):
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
            binary = str(Path(directory) / "host-input-lifecycle")
            subprocess.run([compiler, "-std=c++20", "-O2", *flags,
                            "-I" + str(ROOT / "upstream/runtime/host"),
                            "-I" + str(ROOT / "native"),
                            "-I" + str(ROOT / "upstream/runtime/runtime/include"),
                            str(ROOT / "tests/host_input_lifecycle.cpp"),
                            str(ROOT / "upstream/runtime/host/keymap.cpp"),
                            *libs, "-o", binary], check=True)
            subprocess.run([binary], check=True, timeout=30)

    def test_window_uses_the_tested_guards(self):
        window = (ROOT / "upstream/runtime/host/window.cpp").read_text()
        self.assertIn("g_port_gate[port].reset_select();", window)
        self.assertIn("g_port_gate[port].select(sel, st, SDL_GetTicks(), game_allowed)", window)
        self.assertNotIn("static Uint32 select_since", window)
        self.assertIn("g_port_gate[port].deliver(game_allowed, at1_host_input::neutral(pressed, lx, ly, rx, ry), physical_select)", window)
        self.assertIn("at1_host_input::neutral(pressed, lx, ly, rx, ry)", window)
        self.assertIn("g_desktop.handle(e, !g_menu.is_open() && !g_port_gate[0].blocked()", window)
        self.assertIn("g_desktop.publish_environment(ps2::external_gs_selected(), ps2::g_options.widescreen, !g_menu.is_open() && !g_port_gate[0].blocked())", window)
        self.assertIn("(g_desktop.focused() || !g_script.empty())", window)


if __name__ == "__main__":
    unittest.main()
