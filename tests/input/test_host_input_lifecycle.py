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
    def test_controller_queue_lifetime(self):
        compiler = os.environ.get("CXX") or shutil.which("c++")
        if not compiler:
            self.skipTest("C++20 compiler unavailable")
        flags, libs = sdl_flags()
        window = (ROOT / "upstream/runtime/host/window/input.cpp").read_text()
        cycle = (ROOT / "upstream/runtime/core/host/window/input_cycle.inl").read_text()
        owners = ROOT / "upstream/runtime/host/window"
        settings = (owners / "settings.cpp").read_text()
        bindings = (owners / "bindings.cpp").read_text()
        state = (owners / "controls_internal.hpp").read_text()
        fixture = (ROOT / "tests/input/controller_queue_lifecycle.cpp").read_text()
        # Compile production admission and dispatch; only rendering/settings
        # and the guest sink are substituted.
        controls = source_function(settings, "bool system_controls_event(")
        parts = {
            "BUTTON_ENUM": state[state.index("enum Button :"):state.index("extern at1_host_input::Activity")],
            "BINDING_HELPERS": "\n".join(source_function(bindings, signature) for signature in
                ("bool controller_input(", "SDL_JoystickID controller_id(const", "SDL_JoystickID controller_id(SDL_GameController")),
            "CONTROLLER_CONNECTION": window[window.index("void open_pad("):window.index("void controller_button_event(")],
            "CONTROLLER_EVENT": source_function(window, "void controller_button_event("),
            "CONTROLS_ADMISSION": controls[:controls.index("    // Escape is reserved")] + "    return false;\n}\n",
            "POLL_PORT": source_function(window, "void poll_port(").replace("void poll_port(", "void poll_port_production("),
            "ACTION_DRAIN": source_function(window, "void drain_native_actions() {"),
        }
        start = window.index("    g_cursor.event(e,")
        parts["EVENT_ROUTING"] = window[window.index("\n", start)+1:window.index("    if (menu_owned)", start)]
        start = window.index("    if (e.type == SDL_CONTROLLERAXISMOTION)", start)
        parts["MOTION_ROUTING"] = window[start:window.index("    drain_native_actions();", start)]
        start = cycle.index("        host_input::device_event(e,")
        parts["HOTPLUG_ROUTING"] = cycle[start:cycle.index(";", start)+1]
        for name, source in parts.items():
            fixture = fixture.replace("/*" + name + "*/", source)
        with tempfile.TemporaryDirectory() as directory:
            cpp = Path(directory) / "controller-queue.cpp"
            cpp.write_text(fixture)
            binary = str(Path(directory) / "controller-queue")
            subprocess.run([compiler, "-std=c++20", "-O1", "-Wall", "-Wextra", "-Werror",
                            "-fsanitize=address,undefined", "-fno-sanitize-recover=all",
                            *([] if os.name == 'nt' else ['-no-pie']), *flags,
                            "-I" + str(ROOT / "upstream/runtime/host"), "-I" + str(ROOT / "upstream/runtime/core/host"),
                            "-I" + str(ROOT / "native"),
                            "-I" + str(ROOT / "upstream/runtime/runtime/include"), "-I" + str(ROOT / "upstream/runtime/core/runtime/include"),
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

    def capture_source(self):
        owners = ROOT / "upstream/runtime/host/window"
        bindings = (owners / "bindings.cpp").read_text()
        functions = [source_function(bindings, signature) for signature in
                     ("bool controller_input(", "SDL_JoystickID controller_id(const",
                      "SDL_JoystickID controller_id(SDL_GameController", "int binding_input(", "bool binding_cancelled(")]
        functions.append(source_function((owners / "settings.cpp").read_text(), "bool system_controls_event("))
        return "\n".join(functions)

    def test_wheel_binding_consumer(self):
        self.run_host('wheel_binding_consumer', 'capture_event.inc', self.capture_source())

    def test_binding_capture_hotplug(self):
        source = (ROOT / 'upstream/runtime/host/window/input.cpp').read_text()
        poll = source_function(source, 'static void poll_controllers(')
        self.run_host('binding_capture_hotplug', 'capture_event.inc',
                      self.capture_source() + poll[:poll.index('    poll_port(0);')] + '}\n')

    def run_host(self, name, include=None, content=None):
        with tempfile.TemporaryDirectory() as directory:
            if include:
                (Path(directory) / include).write_text(content)
            run_keymap_fixture(Path(__file__).with_name(name + '.cpp'), directory)


if __name__ == "__main__":
    unittest.main()
