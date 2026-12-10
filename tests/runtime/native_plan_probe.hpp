#pragma once

#include "ps2/cpu.hpp"
#include <cassert>

namespace native_probe {
enum class Phase { before = 7 };
inline void before(ps2::Cpu &cpu, Phase phase) {
    assert(phase == Phase::before);
    assert(cpu.r[20].w[0] == cpu.r[21].w[0]);
    ++cpu.r[20].d[0];
}
inline void after(ps2::Cpu &cpu) {
    assert(cpu.r[20].w[0] == cpu.r[21].w[0] + 1);
    ++cpu.r[21].d[0];
}
inline unsigned loaded(ps2::Cpu &cpu, unsigned value, unsigned address) {
    // The address and CPU's target register must retain their pre-load value.
    assert(address == 0x1fffcu + (cpu.r[4].w[0] - 7) * 4);
    assert(cpu.r[15].w[0] == address);
    assert(value == (cpu.r[4].w[0] == 7 ? 0x10060u : 0x14010u));
    ++cpu.r[22].d[0];
    return value;
}
inline unsigned result(ps2::Cpu &cpu, unsigned value) {
    assert(value == 1);
    ++cpu.r[23].d[0];
    return value + 1;
}
inline void replace_case(ps2::Cpu &cpu) {
    ++cpu.r[5].d[0];
    cpu.r[2].d[0] = 0x11;
    cpu.budget -= 5;
}
}
