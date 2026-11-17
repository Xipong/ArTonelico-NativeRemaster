#include "desktop_pointer.hpp"
#include <cassert>
#include <iostream>

using namespace desktop_input;
int main() {
    PointerBridge bridge;
    PointerCommand command;
    const HostEnvironment live{true,true,false,false,7};
    const Surface dialogue{SurfaceKind::dialogue,3,10,true,true};
    const Surface menu{SurfaceKind::menu,4,10,true,true,true};
    const auto blocked=[&](const HostEnvironment &next) {
        bridge.publish_environment(live);bridge.publish(dialogue);
        assert(bridge.click(10,32000,32000,false).buttons==(1u<<13));
        bridge.publish_environment(next);
        assert(bridge.click(10,32000,32000,false).owned); // no raw mouse fallback
        assert(!bridge.click(10,32000,32000,false).buttons);
        assert(!bridge.click(10,32000,32000,true).buttons);
        assert(!bridge.dialogue_current(10,3,false));
        bridge.publish_environment(live); // focus/renderer/viewport restored, no new native publication
        assert(!bridge.dialogue_current(10,3,false));
        bridge.publish(dialogue);assert(bridge.dialogue_current(10,3,false));

        bridge.publish(menu);assert(bridge.click(10,32000,32000,false).owned);
        bridge.publish_environment(next);
        bridge.click(10,32000,32000,false);bridge.wheel(10,32000,32000,1);
        assert(!bridge.take(10,4,command));
        bridge.publish_environment(live);assert(!bridge.take(10,4,command));
        bridge.publish(menu);bridge.wheel(10,32000,32000,-1);
        assert(bridge.take(10,4,command) && command.action==PointerAction::decrement);
    };
    blocked({true,false,false,false,7}); // Alt+Tab or host menu
    blocked({true,true,true,false,7});  // external renderer
    blocked({true,true,false,false,8}); // window/DPI change
    blocked({true,true,false,true,7});  // aspect transform, even with an unchanged revision
    blocked({false,true,false,false,7});
    blocked({true,true,false,false,0});
    bridge.publish_environment(live);bridge.publish(dialogue);
    bridge.publish_environment(live);assert(bridge.dialogue_current(12,3,false));
    assert(!bridge.dialogue_current(13,3,false)); // unchanged context retains the existing clock contract
    PointerBridge unpublished;unpublished.publish(dialogue);
    assert(!unpublished.click(10,32000,32000,false).buttons);
    unpublished.publish_environment(live);
    assert(!unpublished.dialogue_current(10,3,false));
    unpublished.publish(dialogue);assert(unpublished.dialogue_current(10,3,false));
    std::cout << "host pointer environment PASS: focus, renderer, viewport, aspect, publication and queued inputs\n";
}
