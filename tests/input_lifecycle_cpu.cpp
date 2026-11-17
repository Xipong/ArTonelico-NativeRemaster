#include "at1_input_lifecycle.hpp"
#include <cassert>
#include <iostream>

using at1::input::PortGate;
using at1::input::SelectGate;
int main() {
    SelectGate select;
    assert(!select.poll(true,false,0));
    assert(!select.poll(true,false,299));
    assert(select.poll(true,false,300));
    assert(select.poll(false,false,301));
    assert(!select.poll(false,false,381));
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
    std::cout << "input lifecycle PASS: delayed Select, release, focus, menus, drift, reconnect and wrapping clock\n";
}
