#include "at1_input_lifecycle.hpp"
#include "controller_button_state.hpp"
#include <cassert>
#include <iostream>

using at1::input::PortGate;
using at1::input::SelectGate;
int main() {
    SelectGate select;
    assert(!select.poll(true,false,0));
    assert(!select.poll(true,false,299));
    assert(select.poll(true,false,300));
    assert(!select.poll(false,false,301)); // a reported hold releases immediately
    assert(!select.poll(false,false,381));
    // A hold never sampled past the threshold still needs a compensating tap.
    assert(!select.poll(true,false,400));
    assert(select.poll(false,false,750));
    assert(select.poll(false,false,829));
    assert(!select.poll(false,false,830));
    // A fresh short press must not merge into the previous tap.
    assert(!select.poll(true,false,900));
    assert(select.poll(false,false,901));
    assert(!select.poll(true,false,902));
    assert(select.poll(false,false,903));
    assert(!select.poll(false,false,983));
    select.reset();
    assert(!select.poll(true,false,UINT32_MAX-100));
    assert(select.poll(true,false,199));

    PortGate gate;
    assert(gate.deliver(true,true,false));
    gate.suspend();
    // Regression: a held Select has no emulated button during its initial
    // delay, but the port must still wait for the physical release.
    for(unsigned now:{0u,1u,299u,300u,900u}) {
        assert(!gate.select(true,false,now,true));
        assert(!gate.deliver(true,true,true));
        assert(gate.blocked());
    }
    assert(!gate.select(false,false,901,true));
    assert(!gate.deliver(true,true,false));
    assert(!gate.blocked());
    assert(!gate.select(false,false,902,true)); // release cannot synthesize a delayed tap
    assert(gate.deliver(true,true,false));
    assert(!gate.select(true,false,1000,true));
    assert(!gate.select(true,false,1299,true));
    assert(gate.select(true,false,1300,true)); // a fresh physical press works

    // Both a held Select and an already queued short tap are discarded at
    // a host transition. Neither survives returning before its 80 ms expiry.
    gate.suspend();
    assert(!gate.deliver(true,true,false));
    assert(!gate.select(true,false,1400,true));
    assert(gate.select(false,false,1401,true));
    gate.suspend();
    assert(!gate.select(false,false,1402,true));
    assert(!gate.deliver(true,true,false));
    assert(!gate.select(false,false,1403,true));

    // Closed menus and focus regain need a neutral pad, including stick input;
    // the neutral sample itself remains suppressed for one host poll.
    assert(!gate.deliver(false,true,false));assert(gate.blocked());
    assert(!gate.deliver(false,true,false));assert(gate.blocked());
    assert(!gate.deliver(true,false,false));assert(gate.blocked());
    assert(!gate.deliver(true,true,false));assert(!gate.blocked());
    assert(gate.deliver(true,false,false));
    assert(!gate.select(true,false,1500,true));
    assert(!gate.select(true,true,1501,true));
    assert(!gate.select(false,false,1502,true));
    assert(!gate.select(true,false,1600,true));gate.reset_select();
    assert(!gate.select(false,false,1601,true)); // detached controller has no pending tap

    // A controller confirm pressed and released during a host hitch must
    // survive the final neutral SDL poll until the game samples a frame.
    at1_host_input::ControllerButtons buttons;
    constexpr std::uint16_t confirm = 1u << 13, cancel = 1u << 14;
    buttons.event(confirm, true, true);
    buttons.event(confirm, false, true);
    assert(buttons.sample(0, 40, true) == confirm);
    assert(buttons.sample(0, 40, true) == confirm);
    assert(buttons.sample(0, 41, true) == 0);
    // Holding still uses the original physical state across game frames.
    assert(buttons.sample(confirm, 42, true) == confirm);
    assert(buttons.sample(confirm, 43, true) == confirm);
    assert(buttons.sample(0, 43, true) == 0);
    // Independent taps in one event batch do not overwrite one another.
    buttons.event(confirm, true, true); buttons.event(confirm, false, true);
    buttons.event(cancel, true, true); buttons.event(cancel, false, true);
    assert(buttons.sample(0, 44, true) == (confirm | cancel));
    assert(buttons.sample(0, 45, true) == 0);
    // Opening PC settings or losing focus revokes queued gameplay immediately.
    buttons.event(confirm, true, true); buttons.event(confirm, false, true);
    buttons.suppress();
    assert(buttons.sample(0, 45, true) == 0);
    buttons.event(confirm, true, false); buttons.event(confirm, false, false);
    assert(buttons.sample(0, 46, true) == 0);
    // Closing the PC menu with a held pad cannot retire the physical release
    // gate just because the menu consumed its press.
    gate.suspend();
    buttons.event(confirm, true, false);
    auto pressed = std::uint16_t(confirm | buttons.sample(confirm, 47, false));
    assert(!gate.deliver(true, pressed == 0, false)); assert(gate.blocked());
    buttons.event(confirm, false, false);
    pressed = buttons.sample(0, 48, false);
    assert(!gate.deliver(true, pressed == 0, false)); assert(!gate.blocked());
    buttons.event(cancel, true, true); buttons.event(cancel, false, true);
    pressed = buttons.sample(0, 49, true);
    assert(gate.deliver(true, pressed == 0, false)); assert(pressed == cancel);
    // A removed controller cannot leave a queued command for its replacement.
    buttons.reset(); assert(buttons.sample(0, 49, true) == 0);
    std::cout << "input lifecycle PASS: delayed Select, release, focus, menus, drift, reconnect and wrapping clock\n";
}
