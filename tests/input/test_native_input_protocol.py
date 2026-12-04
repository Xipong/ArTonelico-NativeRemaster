"""Pointer actions and context retirement."""
from pathlib import Path
import os
import shlex
import subprocess
ROOT=Path(__file__).resolve().parents[2]
HOST=ROOT/'upstream/runtime/host'


def test_pointer_commands_roundtrip_and_retire_on_context_change(tmp_path):
    source = tmp_path / 'protocol.cpp'
    source.write_text(r'''
#include "desktop_pointer.hpp"
#include <cassert>
#include <vector>
using namespace desktop_input;
int main() {
    PointerBridge bridge;
    HostEnvironment environment{};
    environment.published = environment.focused = true;
    environment.viewport_revision = 7;
    bridge.publish_environment(environment);
    Surface surface{};
    surface.kind = SurfaceKind::menu;
    surface.generation = 17;
    surface.frame = 40;
    surface.can_cancel = surface.can_adjust = true;
    bridge.publish(surface);
    PointerCommand command{};
    auto clicked = bridge.click(41, 12000, 34000, false);
    assert(clicked.owned && !clicked.buttons);
    assert(bridge.take(41, surface.generation, command));
    assert(command.action == PointerAction::activate);
    assert(command.x == 12000 && command.y == 34000);
    assert(command.frame == 41 && command.presented_frame == 40);
    assert(command.generation == surface.generation);
    assert(!bridge.take(41, surface.generation, command));
    for (int direction : {-1, 1}) {
        bridge.wheel(41, 5000, 6000, direction);
        assert(bridge.take(41, surface.generation, command));
        assert(command.action == (direction < 0 ? PointerAction::decrement : PointerAction::increment));
        assert(command.x == 5000 && command.y == 6000);
    }
    // Cancel replaces pending activation; the old action cannot leak afterwards.
    bridge.click(41, 12000, 34000, false);
    bridge.click(41, 1000, 2000, true);
    assert(bridge.take(41, surface.generation, command));
    assert(command.action == PointerAction::cancel);
    assert(!bridge.take(41, surface.generation, command));
    // Deferred delivery obeys the same context checks as synchronous delivery.
    std::vector<PointerDispatch> delayed;
    bridge.set_event_sink([&](const PointerDispatch &value) { delayed.push_back(value); });
    bridge.click(41, 15000, 25000, false);
    assert(delayed.size() == 1);
    assert(bridge.submit(delayed.back(), 41));
    assert(bridge.take(41, surface.generation, command));
    assert(command.action == PointerAction::activate && command.x == 15000);
    bridge.click(41, 16000, 26000, false);
    environment.focused = false;
    bridge.publish_environment(environment);
    assert(!bridge.submit(delayed.back(), 41));
    assert(!bridge.take(41, surface.generation, command));
    environment.focused = true;
    bridge.publish_environment(environment);
    assert(!bridge.submit(delayed.back(), 41)); // regaining focus cannot revive a click
    bridge.publish(surface);
    bridge.click(41, 17000, 27000, false);
    const auto previous = delayed.back();
    ++environment.viewport_revision;
    bridge.publish_environment(environment);
    bridge.publish(surface);
    assert(!bridge.submit(previous, 41));
    bridge.click(41, 18000, 28000, false);
    assert(!bridge.submit(delayed.back(), 44)); // stale source event
    bridge.clear();
    assert(!bridge.submit(delayed.back(), 41));
}
''')
    binary = tmp_path / 'protocol'
    subprocess.run([*shlex.split(os.environ.get('CXX', 'g++')), '-std=c++20',
                    '-Wall', '-Wextra', '-Werror', '-pthread', '-I' + str(HOST),
                    str(source), '-o', str(binary)], check=True, timeout=30)
    subprocess.run([str(binary)], check=True, timeout=10)
