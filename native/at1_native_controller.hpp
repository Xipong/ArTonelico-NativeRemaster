#pragma once

#include <array>
#include <cstdint>
#include "ps2/cpu.hpp"

namespace ps2 { struct Cpu; }

namespace ps2::at1_native_controller {

// The EE thread publishes complete tick samples. Both the game and the serial
// driver see the same sample until the next tick. SDL only reads the motors.
struct Sample {
    std::uint16_t buttons{};
    std::array<std::uint8_t, 4> axes{128, 128, 128, 128};
    std::uint8_t l2 = 255, r2 = 255;
    bool connected{};
    bool operator==(const Sample &) const = default;

    std::uint8_t pressure(unsigned index) const {
        constexpr std::array<unsigned, 12> order{5, 7, 4, 6, 12, 13, 14, 15, 10, 11, 8, 9};
        if (!(buttons & (1u << order[index]))) return 0;
        return index == 10 ? l2 : index == 11 ? r2 : 255;
    }
};

void publish(unsigned port, const Sample &);
const Sample &sample(unsigned port);
void neutralize_ports();
bool drive_motors(unsigned port, bool small, std::uint8_t large);
std::uint16_t rumble(unsigned port);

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
