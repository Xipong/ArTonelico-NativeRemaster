"""Exercise the SDL host input lifecycle path."""
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from sdl_host_build import run_keymap_fixture, sdl_flags, source_function

ROOT = Path(__file__).resolve().parents[2]


class HostInputLifecycle(unittest.TestCase):
    def test_menu_stick_sync_and_first_push(self):
        compiler = os.environ.get("CXX") or shutil.which("c++")
        if not compiler:
            self.skipTest("C++20 compiler unavailable")
        window = (ROOT / "upstream/runtime/host/window/input.cpp").read_text()
        sync_start = window.index("void sync_menu_stick(")
        start = window.rfind("constexpr int menu_stick_direction(", 0, sync_start)
        policy = window[sync_start if start == -1 else start:window.index("// a new controller", sync_start)]
        handler = "if (const int step = step_menu_stick(e.caxis.value, g_stick_step)) move(step);"
        source = r"""
#include <cassert>
#include <cstdlib>
struct Pad { int axis; };
Pad first{}, second{};
Pad *g_pads[2]{&first, &second};
int g_stick_step{};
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
        first.axis = sign * 12000; sync_menu_stick();
        assert(event_step(10, sign * 18000) == 0);
        assert(event_step(10, sign * 25000) == sign);
        assert(event_step(10, sign * 15000) == 0);
        assert(event_step(10, sign * 25000) == 0);
        assert(event_step(10, sign * 7000) == 0);
        assert(event_step(10, sign * 25000) == sign);
        assert(event_step(10, -sign * 25000) == -sign);

        // A genuinely held direction is not a new push after resync.
        first.axis = sign * 25000; sync_menu_stick();
        assert(event_step(20, sign * 28000) == 0);
        assert(event_step(20, 0) == 0);
        assert(event_step(20, sign * 28000) == sign);
    }
    g_pads[0] = nullptr; sync_menu_stick();
    assert(g_stick_step == 0);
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
        window = (ROOT / "upstream/runtime/host/window/input.cpp").read_text()
        owners = ROOT / "upstream/runtime/host/window"
        menu = (owners / "quick_menu.cpp").read_text()
        settings = (owners / "settings.cpp").read_text()
        bindings = (owners / "bindings.cpp").read_text()
        state = (owners / "controls_internal.hpp").read_text()
        fixture = (ROOT / "tests/input/controller_queue_lifecycle.cpp").read_text()
        # Compile production admission and dispatch; only rendering/settings
        # and the guest sink are substituted.
        controls = source_function(settings, "bool system_controls_event(")
        menu_admission = source_function(menu, "bool menu_event(")
        parts = {
            "BUTTON_ENUM": state[state.index("enum Button :"):state.index("extern at1_host_input::Activity")],
            "BINDING_HELPERS": "\n".join(source_function(bindings, signature) for signature in
                ("bool controller_input(", "SDL_JoystickID controller_id(const", "SDL_JoystickID controller_id(SDL_GameController")),
            "CONTROLLER_CONNECTION": window[window.index("constexpr int menu_stick_direction("):window.index("void controller_button_event(")],
            "CONTROLLER_EVENT": source_function(window, "void controller_button_event("),
            "CONTROLS_ADMISSION": controls[:controls.index("    if (g_controls_wait_release)")] + "    return false;\n}\n",
            "MENU_ADMISSION": menu_admission[:menu_admission.index("    const auto move =")] + "    return g_menu.is_open();\n}\n",
            "POLL_PORT": source_function(window, "void poll_port(").replace("void poll_port(", "void poll_port_production("),
            "ACTION_DRAIN": source_function(window, "void drain_native_actions() {"),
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
        self.run_host('host_input_lifecycle')

    def test_mouse_event_coordinates(self):
        self.run_host('mouse_event_coordinates')

    def test_joycon_pair_consumer(self):
        owners = ROOT / "upstream/runtime/host/window"
        source = (owners / "input.cpp").read_text()
        state = (owners / "controls_internal.hpp").read_text()
        enum = state[state.index("enum Button :"):state.index("extern at1_host_input::Activity")]
        self.run_host('joycon_pair_consumer', 'joycon-host.inc', enum +
                      source_function(source, "void controller_button_event(") +
                      source_function(source, "void drain_native_actions() {"))

    def test_wheel_binding_consumer(self):
        owners = ROOT / "upstream/runtime/host/window"
        bindings = (owners / "bindings.cpp").read_text()
        functions = [source_function(bindings, signature) for signature in
                     ("bool controller_input(", "int binding_input(", "bool binding_cancelled(")]
        functions.append(source_function((owners / "quick_menu.cpp").read_text(), "bool capture_event("))
        self.run_host('wheel_binding_consumer', 'capture_event.inc', "\n".join(functions))

    def run_host(self, name, include=None, content=None):
        with tempfile.TemporaryDirectory() as directory:
            if include:
                (Path(directory) / include).write_text(content)
            run_keymap_fixture(Path(__file__).with_name(name + '.cpp'), directory)


if __name__ == "__main__":
    unittest.main()
