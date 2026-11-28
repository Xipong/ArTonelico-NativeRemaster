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
        if os.environ.get("SDL2_INCLUDE_DIR"):
            flags = ["-I" + os.environ["SDL2_INCLUDE_DIR"]]
            libs = [os.environ.get("SDL2_LIBRARY", "-lSDL2")]
        elif shutil.which("sdl2-config"):
            flags = shlex.split(subprocess.check_output(["sdl2-config", "--cflags"], text=True))
            libs = shlex.split(subprocess.check_output(["sdl2-config", "--libs"], text=True))
        else:
            self.skipTest("SDL2 development headers unavailable")
        window = (ROOT / "upstream/runtime/host/window.cpp").read_text()
        fixture = (ROOT / "tests/input/controller_queue_lifecycle.cpp").read_text()
        # Compile the actual owners, including their ordering in poll(). Only
        # rendering/settings and the game's controller sink are substituted.
        parts = {
            "BUTTON_ENUM": window[window.index("enum Button :"):window.index("at1_host_input::Activity g_input_activity")],
            "CONTROLLER_OPEN": window[window.index("constexpr int menu_stick_direction("):window.index("void close_pad(")],
            "CONTROLLER_CLOSE": window[window.index("void close_pad("):window.index("void controller_button_event(")],
            "CONTROLLER_EVENT": window[window.index("void controller_button_event("):window.index("// --- PS2_PAD_SCRIPT")],
            "CONTROLS_ADMISSION": window[window.index("bool system_controls_event(const SDL_Event &e) {"):window.index("    if(g_controls_wait_release)", window.index("bool system_controls_event(const SDL_Event &e) {"))] + "    return false;\n}\n",
            "MENU_ADMISSION": window[window.index("bool menu_event("):window.index("    const auto side =", window.index("bool menu_event("))] + "    return input;\n}\n",
            "POLL_PORT": window[window.index("void poll_port("):window.index("// keys.ini with some lines changed")].replace("void poll_port(", "void poll_port_production("),
            "ACTION_DRAIN": window[window.index("void drain_native_actions() {"):window.index("// Keys, buttons and the mouse for the menu.")],
        }
        start = window.index("        g_cursor.event(e,")
        parts["EVENT_ROUTING"] = window[window.index("\n", start)+1:window.index("        if (menu_owned)", start)]
        start = window.index("        if (e.type == SDL_CONTROLLERDEVICEREMOVED)")
        parts["DISCONNECT_ROUTING"] = window[start:window.index("\n", start)]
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
            window = (ROOT / "upstream/runtime/host/window.cpp").read_text()
            start = window.index("    g_desktop.set_event_sink(")
            sink = window[start:window.index("    const bool focused=",start)]
            sink = sink.replace("g_desktop.set_event_sink", "streamed.set_event_sink").replace("[](", "[&](").replace("[] {", "[&] {")
            fixture = (ROOT / "tests/input/host_input_lifecycle.cpp").read_text().replace("/*NATIVE_DESKTOP_SINK*/",sink)
            cpp = Path(directory) / "host-input-lifecycle.cpp"
            cpp.write_text(fixture)
            subprocess.run([compiler, "-std=c++20", "-O2", *flags,
                            "-I" + str(ROOT / "upstream/runtime/host"),
                            "-I" + str(ROOT / "native"),
                            "-I" + str(ROOT / "upstream/runtime/runtime/include"),
                            str(cpp),
                            str(ROOT / "upstream/runtime/host/keymap.cpp"),
                            *libs, "-o", binary], check=True)
            subprocess.run([binary], check=True, timeout=30)

    def test_window_uses_the_tested_guards(self):
        window = (ROOT / "upstream/runtime/host/window.cpp").read_text()
        self.assertIn("g_port_gate[port].reset_select();", window)
        self.assertIn("g_port_gate[port].select(sel, st, SDL_GetTicks(), game_allowed)", window)
        self.assertNotIn("static Uint32 select_since", window)
        self.assertNotIn("SDL_SetRelativeMouseMode(", window)
        self.assertNotIn("mouse_stick", window)
        self.assertIn("g_cursor.event(e,", window)
        self.assertIn("g_port_gate[port].deliver(game_allowed, at1_host_input::neutral(pressed, lx, ly, rx, ry), physical_select)", window)
        self.assertIn("at1_host_input::neutral(pressed, lx, ly, rx, ry)", window)
        self.assertIn("g_desktop.handle(e, !g_menu.is_open() && !g_port_gate[0].blocked()", window)
        self.assertIn("g_desktop.publish_environment(ps2::g_options.widescreen, !g_menu.is_open() && !g_port_gate[0].blocked())", window)
        self.assertIn("(g_desktop.focused() || !g_script.empty())", window)


if __name__ == "__main__":
    unittest.main()
