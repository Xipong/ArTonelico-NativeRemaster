"""Pointer actions and context retirement."""
from native_fixture_build import NativeProgram, WARNINGS, run_native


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
    // A redraw can temporarily disable scroll or Back on the same menu.
    // Re-enabling it must not replay old commands from either queue.
    for (bool deferred : {false,true}) for (bool wheel : {false,true}) {
        bridge.publish(surface);
        delayed.clear();
        if (wheel) bridge.wheel(41,5000,6000,1);
        else bridge.click(41,5000,6000,true);
        assert(delayed.size()==1);
        if (!deferred) assert(bridge.submit(delayed.back(),41));
        auto disabled=surface;
        if (wheel) disabled.can_adjust=false;
        else disabled.can_cancel=false;
        bridge.publish(disabled);
        bridge.publish(surface);
        if (deferred) assert(!bridge.submit(delayed.back(),41));
        assert(!bridge.take(41,surface.generation,command));
    }
    // Dropping one capability must preserve the other and a pending click,
    // whether the host has delivered these events or still holds them.
    const auto wheel_owner = [&] {
        std::uint64_t token = 0;
        bridge.wheel_window(41,10,10,{0,0,640,480},environment.viewport_revision,
                            [&](std::uint64_t owner) { token=owner; return 0; });
        assert(token);
        return token;
    };
    for (bool deferred : {false,true}) for (bool wheel : {false,true}) {
        bridge.publish(surface);
        delayed.clear();
        bridge.click(41,5000,6000,true);
        bridge.wheel(41,5000,6000,-1);
        bridge.click(41,7000,8000,false);
        assert(delayed.size()==3);
        if (!deferred) for (auto event : delayed) assert(bridge.submit(event,41));
        const auto owner=wheel_owner();
        auto disabled=surface;
        if (wheel) disabled.can_adjust=false;
        else disabled.can_cancel=false;
        bridge.publish(disabled);
        const auto interim=wheel_owner();
        assert((owner!=interim)==wheel);
        bridge.publish(surface);
        assert((interim!=wheel_owner())==wheel);
        if (deferred) {
            assert(bridge.submit(delayed[0],41)==wheel);
            assert(bridge.submit(delayed[1],41)!=wheel);
            assert(bridge.submit(delayed[2],41));
        }
        assert(bridge.take(41,surface.generation,command));
        assert(command.action==(wheel ? PointerAction::cancel : PointerAction::decrement));
        assert(bridge.take(41,surface.generation,command));
        assert(command.action==PointerAction::activate && command.x==7000);
        assert(!bridge.take(41,surface.generation,command));
    }
    // A native pad edge supersedes the pending click without requiring
    // another frame. An older reader cannot discard the new menu's input.
    bridge.click(41,5000,6000,false);
    bridge.discard_commands(surface.generation);
    assert(!bridge.submit(delayed.back(),41));
    bridge.click(41,7000,8000,false);
    bridge.discard_commands(surface.generation-1);
    assert(bridge.submit(delayed.back(),41));
    assert(bridge.take(41,surface.generation,command) && command.x==7000);
}
''')
    program = NativeProgram((source,), ('upstream/runtime/host',), (*WARNINGS, '-pthread'), compiler='g++', timeout=30)
    run_native(program.build(tmp_path/'protocol'), timeout=10)
