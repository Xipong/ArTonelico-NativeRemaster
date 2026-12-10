// Exercise planned calls through the real generated dispatch and EE budget.
#include "ps2/generated.hpp"
#include "ps2/system.hpp"
#include <cassert>

void register_generated_code();
#define AT1_FIXTURE_ABORT_MMIO
#include "../fixtures/ee_ram_only.hpp"
namespace ps2 {
Options g_options;
void halt(const std::string &) { std::abort(); }
bool preempt(Cpu &) { std::abort(); }
}

int main() {
    using namespace ps2;
    register_generated_code();
    st32(0x1fffc, 0x10060);
    st32(0x20000, 0x14010);
    for (unsigned id : {6u, 7u, 8u, 9u}) {
        Cpu cpu{};
        cpu.pc = 0x10000;
        cpu.r[4].d[0] = id;
        cpu.r[31].d[0] = kHandlerReturn;
        cpu.budget = 100;
        dispatch(cpu, 0, 0);
        const bool inside = id == 7 || id == 8;
        assert(cpu.pc == kHandlerReturn);
        assert(cpu.r[2].w[0] == (id == 7 ? 0x11u : id == 8 ? 0x22u : 0x99u));
        assert(cpu.r[6].w[0] == unsigned(inside));
        assert(cpu.r[5].w[0] == (inside ? 2u : 0u));
        assert(cpu.r[20].w[0] == unsigned(inside));
        assert(cpu.r[21].w[0] == unsigned(inside));
        assert(cpu.r[22].w[0] == unsigned(inside));
        assert(cpu.r[23].w[0] == unsigned(inside));
        assert(cpu.budget == (inside ? 84 : 93));
    }
    // The instruction belongs to the next unit, but also executes inside
    // this unit's branch. Both native calls and their header must follow it.
    Cpu crossing{};
    crossing.pc = 0x13ffc;
    crossing.r[31].d[0] = kHandlerReturn;
    crossing.budget = 100;
    dispatch(crossing, 0, 0);
    assert(crossing.pc == kHandlerReturn && crossing.r[2].w[0] == 0x99);
    assert(crossing.r[6].w[0] == 1 && crossing.budget == 95);
    assert(crossing.r[20].w[0] == 1 && crossing.r[21].w[0] == 1);
    assert(!has_code(0x10180)); // replaced direct call cannot execute its retired callee
    for (unsigned depth : {0u, kMaxDepth}) for (unsigned taken : {0u, 1u}) {
        Cpu cpu{};
        cpu.pc = 0x10100;
        cpu.f[1] = 0x80000000;
        cpu.r[6].w[0] = taken;
        cpu.r[31].d[0] = kHandlerReturn;
        cpu.budget = 100;
        dispatch(cpu, 0, depth);
        assert(cpu.pc == kHandlerReturn && cpu.r[2].w[0] == 0x55);
        assert(cpu.f[0] == 0x80000001);
        assert(cpu.r[4].w[0] == 0x1010c); // source delay sees the newly written link
        assert(cpu.budget == (taken ? 91 : 89));
        assert(!cpu.r[5].w[0] && !cpu.r[7].w[0] && !cpu.r[10].w[0]);
        assert(cpu.r[8].w[0] == !taken && cpu.r[9].w[0] == !taken);
        assert(cpu.r[21].w[0] == taken); // a discarded likely slot still annuls its observers
    }
}
