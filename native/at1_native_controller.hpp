#pragma once

#include "ps2/sio2_ports.hpp"
#include <cstdint>
#include "ps2/cpu.hpp"

namespace ps2 { struct Cpu; }

namespace ps2::at1_native_controller {

using iop::sio2::Sample;
using iop::sio2::publish;
using iop::sio2::sample;
using iop::sio2::neutralize_ports;
using iop::sio2::drive_motors;
using iop::sio2::rumble;

enum class Update { closed, reset, sample };

// These run at the original game input calls on the EE owner.
void open(Cpu &);
void close(Cpu &);
Update refresh();
void set_motors(Cpu &);
void complete_motor_request(Cpu &);
void omit_controller_module(Cpu &);

Update begin_tick(Cpu &);
void finish_tick(Cpu &);

template<class Motors> void finish_sample(Cpu &cpu, Motors motors) {
    cpu.r[4].d[0] = 0;
    if (motors()) finish_tick(cpu);
}

// The compiler supplies bounded calls at the original guest return PCs. Native
// acquisition owns the sample; authored input math and rumble keep their ABI.
template<class Reset, class Sample, class Motors>
void tick(Cpu &cpu, Reset reset, Sample sample, Motors motors) {
    switch (begin_tick(cpu)) {
    case Update::closed: break;
    case Update::reset: if (!reset()) return; break;
    case Update::sample:
        if (sample()) finish_sample(cpu, motors);
        return;
    }
    finish_tick(cpu);
}

}
