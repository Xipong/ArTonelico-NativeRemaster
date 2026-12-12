#include "../fixtures/ram_probe.hpp"
#include "at1_native_controller.hpp"
#include "ps2/memory.hpp"

#include <algorithm>
#include <array>
#include <cassert>
#include <cstdlib>

#ifdef AT1_CONTROLLER_AOT
#include "units.hpp"
#endif

#define AT1_FIXTURE_ABORT_MMIO
#include "../fixtures/ee_ram_only.hpp"

int main() {
    using namespace ps2;
    namespace input = at1_native_controller;
    input::Sample pad0{};
    auto connect = [&](bool connected) { pad0.connected = connected; input::publish(0, pad0); };

    constexpr std::uint32_t pad = 0xadeaa0, patterns = 0xa7d3c0, modules = 0xa7d440;
    constexpr std::uint32_t caller = 0x145674;
    const std::array<std::uint8_t, 18> neutral{0xff, 0xff, 128, 128, 128, 128};
    Cpu cpu{};
    cpu.r[31].d[0] = caller;
    assert(input::refresh() == input::Update::closed);
    input::open(cpu);
    assert(cpu.pc == caller && cpu.r[2].sd[0] == 0);
    for (unsigned index = 0; index != 4; ++index) {
        const auto pattern = patterns + 20 * index;
        assert(ld32(pattern) == UINT32_MAX && ld32(pattern + 16) == UINT32_MAX);
        assert(ld32(pattern + 4) == 0 && ld32(pattern + 8) == 0 && ld32(pattern + 12) == 0);
    }

    connect(false);
    input::publish(1, {.buttons = 0xffff, .connected = true});
    assert(input::refresh() == input::Update::reset);
    assert(std::equal(neutral.begin(), neutral.end(), PS2_RAM + pad + 28));
    connect(true);
    assert(input::refresh() == input::Update::reset);
    assert(ld32(pad + 8) == 1 && ld8(pad + 46) == 3 && ld32(pad + 12) == 0);

    constexpr unsigned right = 5, circle = 13, r2 = 9;
    pad0.buttons = (1 << right) | (1 << circle) | (1 << r2);
    pad0.r2 = 200;
    pad0.axes = {0, 255, 17, 143};
    input::publish(0, pad0);
    // Polling the pad during a menu capture must not observe unrelated RAM.
    constexpr auto capture = 0x1e00000u;
    unsigned unrelated = 0;
    publish_ram_probe(capture,1,[&](std::uint8_t *bytes) { ++unrelated; *bytes=0x5a; });
    assert(input::refresh() == input::Update::sample);
    assert(!unrelated && deferred_ram::pending.load());
    assert(ld8(capture)==0x5a && unrelated==1);
    const std::array<std::uint8_t, 18> expected{0xdf, 0xdd, 0, 255, 17, 143,
                                                255, 0, 0, 0, 0, 0xff, 0, 0, 0, 0, 0, 200};
    assert(std::equal(expected.begin(), expected.end(), PS2_RAM + pad + 28));
    assert(ld32(pad + 12) == expected.size());
    pad0.buttons = 0;
    input::publish(0, pad0);
    assert(input::refresh() == input::Update::sample);
    assert(std::equal(neutral.begin() + 6, neutral.end(), PS2_RAM + pad + 34));
    assert(ld8(pad + 28) == 0xff && ld8(pad + 29) == 0xff);

    st8(pad + 47, 0x39);
    st8(pad + 48, 0x01);
    input::set_motors(cpu);
    assert(cpu.r[2].sd[0] == 1 && input::rumble(0) == 0x9c01 && input::rumble(1) == 0);
    connect(false);
    assert(input::refresh() == input::Update::reset);
    assert(std::equal(neutral.begin(), neutral.end(), PS2_RAM + pad + 28));
    assert(ld32(pad + 8) == 0 && ld32(pad + 12) == 0);
    input::set_motors(cpu);
    assert(cpu.r[2].sd[0] != 1 && input::rumble(0) == 0);
    connect(true);
    assert(input::refresh() == input::Update::reset);
    assert(input::refresh() == input::Update::sample);
    input::set_motors(cpu);
    assert(input::rumble(0) != 0);
    input::close(cpu);
    assert(cpu.pc == caller && input::refresh() == input::Update::closed && input::rumble(0) == 0);

    st32(modules + 2 * 4, 17);
    st32(modules + 4 * 4, 19);
    input::omit_controller_module(cpu);
    assert(cpu.pc == caller && ld32(modules + 3 * 4) == UINT32_MAX);
    assert(ld32(modules + 2 * 4) == 17 && ld32(modules + 4 * 4) == 19);
#ifdef AT1_CONTROLLER_AOT
    // Enter the transformed retail routines via their emitted address tables.
    // The controller module must become ready, then close and clear rumble.
    const auto call=[&](std::uint32_t pc,const std::uint16_t *entries,auto unit) {
        cpu.pc=pc;
        const auto entry=entries[(pc & 0x3fffu)/4u];
        assert(entry);
        unit(cpu,entry,0);
        assert(cpu.pc==caller);
    };
    for(unsigned i=0;i<4;++i)st32(patterns+20*i,0x1234);
    call(0x107fd4,gen::entries_0001,gen::unit_0001);
    for(unsigned i=0;i<4;++i)assert(ld32(patterns+20*i)==UINT32_MAX);
    assert(input::refresh()!=input::Update::closed);
    call(0x10808c,gen::entries_0002,gen::unit_0002);
    assert(input::refresh()==input::Update::closed && input::rumble(0)==0);
    cpu.r[4].w[0]=3;
    st32(modules+12,0);
    call(0x108c30,gen::entries_0002,gen::unit_0002);
    assert(ld32(modules+12)==UINT32_MAX && ld32(modules+8)==17 && ld32(modules+16)==19);

    std::array<std::int64_t, 4> costs{};
    for (unsigned depth : {0u, kMaxDepth}) {
        cpu = {};
        cpu.r[29].d[0] = 0x1e00000;
        cpu.r[28].d[0] = 0x100000;
        cpu.r[31].d[0] = caller;
        pad0 = input::Sample{.buttons = 0x2208, .connected = true};
        input::publish(0, pad0);
        input::open(cpu);
        for (unsigned phase = 0; phase < 4; ++phase) {
            if (phase == 2) connect(false);
            if (phase == 3) input::close(cpu);
            cpu.pc = 0x107e4c;
            cpu.budget = 100000;
            unsigned next_depth = depth;
            for (unsigned step = 0; cpu.pc != caller && step < 32; ++step) {
                const auto pc = cpu.pc;
                if (pc >= 0x104000 && pc < 0x108000)
                    gen::unit_0001(cpu, gen::entries_0001[(pc-0x104000)/4], next_depth);
                else if (pc >= 0x108000 && pc < 0x10c000)
                    gen::unit_0002(cpu, gen::entries_0002[(pc-0x108000)/4], next_depth);
                else if (pc >= 0x3d4000 && pc < 0x3d8000)
                    gen::unit_00B5(cpu, gen::entries_00B5[(pc-0x3d4000)/4], next_depth);
                else assert(false);
                next_depth = 0;
            }
            assert(cpu.pc == caller && cpu.r[29].w[0] == 0x1e00000 && cpu.r[31].w[0] == caller);
            if (phase == 1) assert((ld32(0xadea28)&0xffffu) == pad0.buttons);
            else assert(ld32(0xadea28) == 0);
            const auto used = 100000-cpu.budget;
            if (!depth) costs[phase] = used;
            else assert(costs[phase] == used);
        }
        assert(costs[0] > 0 && costs[1] > 0 && costs[2] > 0 && costs[3] == 0);
    }
#endif

}
