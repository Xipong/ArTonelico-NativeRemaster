#include "at1_native_controller.hpp"
#include "iop/sio2.hpp"
#include "ps2/memory.hpp"

#include <algorithm>
#include <array>
#include <cassert>
#include <cstdlib>

namespace ps2 {
alignas(16) std::uint8_t g_ram[kRamSize]{}, g_spr[kScratchpadSize]{};
std::uint8_t slow_ld8(std::uint32_t) { std::abort(); }
std::uint32_t slow_ld32(std::uint32_t) { std::abort(); }
void slow_st8(std::uint32_t, std::uint8_t) { std::abort(); }
void slow_st16(std::uint32_t, std::uint16_t) { std::abort(); }
void slow_st32(std::uint32_t, std::uint32_t) { std::abort(); }
}

int main() {
    using namespace ps2;
    namespace input = at1_native_controller;
    namespace device = iop::sio2;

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

    device::set_connected(0, false);
    device::set_connected(1, true);
    device::set_buttons(1, 0xffff);
    assert(input::refresh() == input::Update::reset);
    assert(std::equal(neutral.begin(), neutral.end(), PS2_RAM + pad + 28));
    device::set_connected(0, true);
    assert(input::refresh() == input::Update::reset);
    assert(ld32(pad + 8) == 1 && ld8(pad + 46) == 3 && ld32(pad + 12) == 0);

    constexpr unsigned right = 5, circle = 13, r2 = 9;
    device::set_buttons(0, (1 << right) | (1 << circle) | (1 << r2));
    device::set_pressure(0, right, 30);
    device::set_pressure(0, r2, 200);
    device::set_pressure(0, 7, 42); // A released left direction has no pressure.
    constexpr std::array<std::uint8_t, 4> axes{0, 255, 17, 143};
    for (int axis = 0; axis != 4; ++axis) device::set_axis(0, axis, axes[axis]);
    assert(input::refresh() == input::Update::sample);
    const std::array<std::uint8_t, 18> expected{0xdf, 0xdd, 0, 255, 17, 143,
                                                30, 0, 0, 0, 0, 0xff, 0, 0, 0, 0, 0, 200};
    assert(std::equal(expected.begin(), expected.end(), PS2_RAM + pad + 28));
    assert(ld32(pad + 12) == expected.size());
    device::set_buttons(0, 0);
    assert(input::refresh() == input::Update::sample);
    assert(std::equal(neutral.begin() + 6, neutral.end(), PS2_RAM + pad + 34));
    assert(ld8(pad + 28) == 0xff && ld8(pad + 29) == 0xff);

    st8(pad + 47, 0x39);
    st8(pad + 48, 0x01);
    input::set_motors(cpu);
    assert(cpu.r[2].sd[0] == 1 && device::rumble(0) == 0x9c01 && device::rumble(1) == 0);
    device::set_connected(0, false);
    assert(input::refresh() == input::Update::reset);
    assert(std::equal(neutral.begin(), neutral.end(), PS2_RAM + pad + 28));
    assert(ld32(pad + 8) == 0 && ld32(pad + 12) == 0);
    input::set_motors(cpu);
    assert(cpu.r[2].sd[0] != 1 && device::rumble(0) == 0);
    device::set_connected(0, true);
    assert(input::refresh() == input::Update::reset);
    assert(input::refresh() == input::Update::sample);
    input::set_motors(cpu);
    assert(device::rumble(0) != 0);
    input::close(cpu);
    assert(cpu.pc == caller && input::refresh() == input::Update::closed && device::rumble(0) == 0);

    st32(modules + 2 * 4, 17);
    st32(modules + 4 * 4, 19);
    input::omit_controller_module(cpu);
    assert(cpu.pc == caller && ld32(modules + 3 * 4) == UINT32_MAX);
    assert(ld32(modules + 2 * 4) == 17 && ld32(modules + 4 * 4) == 19);
}
