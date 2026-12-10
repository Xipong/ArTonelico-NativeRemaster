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
inline bool retry(ps2::Cpu &cpu) {
    if (!cpu.r[20].w[0]) cpu.r[30] = cpu.r[31];
    ++cpu.r[20].d[0];
    return cpu.r[5].w[0] < 2;
}
inline bool skip_prefix(ps2::Cpu &cpu) { return cpu.r[4].w[0] == 1; }
inline void count_selected(ps2::Cpu &cpu) { ++cpu.r[21].d[0]; }
inline void called(ps2::Cpu &cpu, unsigned pc, unsigned value) {
    assert(pc == 0x10104 && cpu.r[31].w[0] == 0x1010c && value == 0x1010c);
    assert(cpu.budget == 97); // link and delay are visible after the original debit
    cpu.r[2].w[0] = 0x55;
}
inline bool watch(ps2::Cpu &cpu, unsigned pc, auto resume) {
    assert(cpu.r[6].w[0] == 1 && cpu.r[31].w[0] == 0x1010c);
    if (pc == 0x10110) assert(cpu.r[9].w[0] == 1 && cpu.budget == -1);
    ++cpu.r[25].w[0];
    if (resume()) return true;
    ++cpu.r[26].w[0];
    return false;
}
inline void restore_return(ps2::Cpu &cpu) { cpu.r[31] = cpu.r[30]; }
inline void finish_wrapped(ps2::Cpu &cpu) {
    restore_return(cpu);
    cpu.pc = cpu.r[31].w[0];
}
inline void wrapped(ps2::Cpu &cpu, auto guest) {
    cpu.r[30] = cpu.r[31];
    ++cpu.r[24].d[0];
    if (guest()) finish_wrapped(cpu);
}
inline bool select_branch(ps2::Cpu &cpu, unsigned pc, unsigned depth) {
    assert(pc == 0x10044 && depth == cpu.r[12].w[0]);
    assert(cpu.budget == 97 && !cpu.r[5].w[0] && cpu.r[7].w[0] == 1);
    ++cpu.r[11].d[0];
    return cpu.r[10].w[0] != 0;
}
inline bool after_setup(ps2::Cpu &cpu) {
    assert(cpu.budget == 99 && cpu.r[7].w[0] == 1);
    ++cpu.r[13].d[0];
    return cpu.r[4].w[0] != 0;
}
inline unsigned asset_registrations{};
template<unsigned Amount> inline unsigned add(unsigned value) { return value + Amount; }
inline unsigned select_resume(ps2::Cpu &cpu) {
    if (!cpu.r[4].w[0]) cpu.pc = 0x100a0 | ps2::kUnwind;
    return cpu.r[4].w[0];
}
inline void own(ps2::Cpu &cpu, unsigned pc, unsigned depth) {
    cpu.r[20].d[0] = pc;
    cpu.r[21].d[0] = depth;
    ++cpu.r[22].d[0];
    cpu.pc = cpu.r[31].w[0];
}
}
