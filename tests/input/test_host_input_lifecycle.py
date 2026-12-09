"""Exercise the SDL host input lifecycle path."""
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from sdl_host_build import run_keymap_fixture, sdl_flags

ROOT = Path(__file__).resolve().parents[2]


class HostInputLifecycle(unittest.TestCase):
    def test_menu_stick_sync_and_first_push(self):
        compiler = os.environ.get("CXX") or shutil.which("c++")
        if not compiler:
            self.skipTest("C++20 compiler unavailable")
        window = (ROOT / "upstream/runtime/host/window.cpp").read_text()
        sync_start = window.index("void sync_menu_stick(")
        start = window.rfind("constexpr int menu_stick_direction(", 0, sync_start)
        policy = window[sync_start if start == -1 else start:window.index("// a new controller", sync_start)]
        handler_start = window.index("            int &was = g_stick_step[")
        handler = window[handler_start:window.index("\n        }", handler_start)]
        source = r"""
#include <cassert>
#include <cstdlib>
struct Pad { int axis; };
Pad first{}, second{};
Pad *g_pads[2]{&first, &second};
int g_stick_step[2]{};
constexpr int SDL_CONTROLLER_AXIS_LEFTY = 1;
int SDL_GameControllerGetAxis(Pad *pad, int axis) {
    assert(axis == SDL_CONTROLLER_AXIS_LEFTY);
    return pad->axis;
}
Pad *SDL_GameControllerGetJoystick(Pad *pad) { return pad; }
int SDL_JoystickInstanceID(Pad *pad) { return pad == &first ? 10 : 20; }
/*POLICY*/
int event_step(int id, int value) {
    struct { struct { int which; int value; } caxis; } e{{id, value}};
    int movement = 0;
    const auto move = [&](int direction) { movement = direction; };
/*HANDLER*/
    return movement;
}
int main() {
    for (const int sign : {-1, 1}) {
        // Mid-band displacement at entry has never activated a direction.
        first.axis = sign * 12000; sync_menu_stick(0);
        assert(event_step(10, sign * 18000) == 0);
        assert(event_step(10, sign * 25000) == sign);
        assert(event_step(10, sign * 15000) == 0);
        assert(event_step(10, sign * 25000) == 0);
        assert(event_step(10, sign * 7000) == 0);
        assert(event_step(10, sign * 25000) == sign);
        assert(event_step(10, -sign * 25000) == -sign);

        // A genuinely held direction is not a new push after resync.
        second.axis = sign * 25000; sync_menu_stick(1);
        assert(event_step(20, sign * 28000) == 0);
        assert(event_step(20, 0) == 0);
        assert(event_step(20, sign * 28000) == sign);
    }
    g_pads[0] = nullptr; sync_menu_stick(0);
    assert(g_stick_step[0] == 0);
}
"""
        source = "#include <initializer_list>\n" + source.replace("/*POLICY*/", policy).replace("/*HANDLER*/", handler)
        with tempfile.TemporaryDirectory() as directory:
            cpp = Path(directory) / "menu-stick.cpp"
            cpp.write_text(source)
            binary = str(Path(directory) / "menu-stick")
            subprocess.run([compiler, "-std=c++20", "-Wall", "-Wextra", "-Werror", str(cpp), "-o", binary], check=True)
            subprocess.run([binary], check=True, timeout=30)

    def test_controller_queue_lifetime(self):
        compiler = os.environ.get("CXX") or shutil.which("c++")
        if not compiler:
            self.skipTest("C++20 compiler unavailable")
        flags, libs = sdl_flags()
        window = (ROOT / "upstream/runtime/host/window.cpp").read_text()
        fixture = (ROOT / "tests/input/controller_queue_lifecycle.cpp").read_text()
        # Compile the actual owners, including their ordering in poll(). Only
        # rendering/settings and the game's controller sink are substituted.
        parts = {
            "BUTTON_ENUM": window[window.index("enum Button :"):window.index("at1_host_input::Activity g_input_activity")],
            "CONTROLLER_CONNECTION": window[window.index("constexpr int menu_stick_direction("):window.index("void controller_button_event(")],
            "CONTROLLER_EVENT": window[window.index("void controller_button_event("):window.index("// --- PS2_PAD_SCRIPT")],
            "CONTROLS_ADMISSION": window[window.index("bool system_controls_event(const SDL_Event &e) {"):window.index("    if(g_controls_wait_release)", window.index("bool system_controls_event(const SDL_Event &e) {"))] + "    return false;\n}\n",
            "MENU_ADMISSION": window[window.index("bool menu_event("):window.index("    const auto side =", window.index("bool menu_event("))] + "    return input;\n}\n",
            "POLL_PORT": window[window.index("void poll_port("):window.index("// keys.ini with some lines changed")].replace("void poll_port(", "void poll_port_production("),
            "ACTION_DRAIN": window[window.index("void drain_native_actions() {"):window.index("// Keys, buttons and the mouse for the menu.")],
        }
        start = window.index("        g_cursor.event(e,")
        parts["EVENT_ROUTING"] = window[window.index("\n", start)+1:window.index("        if (menu_owned)", start)]
        start = window.index("        if (e.type == SDL_CONTROLLERDEVICEADDED)")
        parts["HOTPLUG_ROUTING"] = window[start:window.index("        if (e.type == SDL_JOYDEVICEADDED", start)]
        for name, source in parts.items():
            fixture = fixture.replace("/*" + name + "*/", source)
        with tempfile.TemporaryDirectory() as directory:
            cpp = Path(directory) / "controller-queue.cpp"
            cpp.write_text(fixture)
            binary = str(Path(directory) / "controller-queue")
            subprocess.run([compiler, "-std=c++20", "-O1", "-Wall", "-Wextra", "-Werror",
                            "-fsanitize=address,undefined", "-fno-sanitize-recover=all", "-no-pie", *flags,
                            "-I" + str(ROOT / "upstream/runtime/host"),
                            "-I" + str(ROOT / "native"),
                            "-I" + str(ROOT / "upstream/runtime/runtime/include"),
                            str(cpp), *libs, "-o", binary], check=True)
            environment = os.environ.copy()
            environment["ASAN_OPTIONS"] = environment.get("ASAN_OPTIONS", "") + ":detect_leaks=0"
            subprocess.run([binary], check=True, timeout=30, env=environment)

    def test_sdl_host_lifetime(self):
        with tempfile.TemporaryDirectory() as directory:
            run_keymap_fixture(ROOT / "tests/input/host_input_lifecycle.cpp", directory)



if __name__ == "__main__":
    unittest.main()
