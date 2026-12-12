// Imported from ps2-native-recomp 15a50b77 (MIT; see ../LICENSE).
// Copyright (c) 2026 Samir Nuri, exoteric33.
// Guest stores and cache control must never redirect a compiled entry.
#include "ps2/generated.hpp"
#include "ps2/system.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace {
void before(ps2::Cpu &c, std::uint32_t, std::uint32_t) { ps2::set32(c.r[2], 1); c.pc = c.r[31].w[0]; }
void after(ps2::Cpu &c, std::uint32_t, std::uint32_t) { ps2::set32(c.r[2], 2); c.pc = c.r[31].w[0]; }
}

int main(int argc, char **argv) {
    const unsigned mode = argc > 1 ? static_cast<unsigned>(std::strtoul(argv[1], nullptr, 0)) : 2u;
    const auto number = argc > 2 ? static_cast<std::int32_t>(std::strtol(argv[2], nullptr, 0)) : 0x64;
    if (mode > 3 || (number != 0x64 && number != 0x68 && number != -0x68)) return 2;
    constexpr std::uint32_t base = 0x01000000;
    const std::uint32_t first[] = {0x03E00008, 0x24020001}; // jr ra; addiu v0, zero, 1
    const std::uint32_t second[] = {0x03E00008, 0x24020002};
    const std::uint16_t entries[] = {1, 0};
    const ps2::UnitInfo units[] = {{base, 8, before, entries}, {}, {base + 16, 8, after, entries}};
    ps2::register_units(units, 3);
    if (!ps2::has_code(base) || ps2::has_code(base+4) || ps2::has_code(base+8) ||
        ps2::has_code(base-4) || !ps2::has_code(base+16) || ps2::has_code(base+24)) return 4;
    std::memcpy(ps2::g_ram + base, first, sizeof first);
    ps2::Cpu c{}; c.pc = base; c.r[31].w[0] = 0x00100000;
    ps2::dispatch(c, 0, 0);
    if (c.r[2].w[0] != 1) return 3;
    std::memcpy(ps2::g_ram + base, second, sizeof second);
    c.r[3].w[0] = number; c.r[4].w[0] = mode;
    ps2::syscall(c, 0x00100000);
    c.pc = base;
    ps2::dispatch(c, 0, 0);
    if (c.r[2].w[0] != 1) return 5;
    c.pc = base + 16;
    ps2::dispatch(c, 0, 0);
    if (c.r[2].w[0] != 2) return 6;
    ps2::register_units(nullptr, 0);
    if (ps2::has_code(base) || ps2::has_code(base+16)) return 7;
    std::printf("instruction cache: syscall %02X mode %u PASS, fixed ELF entries and holes\n", static_cast<unsigned>(number), mode);
    return 0;
}
