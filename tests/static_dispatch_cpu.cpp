#include "ps2/generated.hpp"
#include "ps2/system.hpp"
#include "dispatch_cache.hpp"

#include <array>
#include <cassert>
#include <cstdio>
#include <string>

namespace ps2 {
alignas(16) std::uint8_t g_ram[kRamSize]{};
alignas(16) std::uint8_t g_spr[kScratchpadSize]{};
Options g_options;
bool g_watch_on = false;
std::uint32_t g_watch_base = 0, g_watch_end = 0;
unsigned halts = 0;
std::string halted_reason;
void halt(const std::string &reason) { ++halts; halted_reason = reason; }
void watch_hit(std::uint32_t, std::uint32_t, const char *) { assert(false); }
std::uint32_t slow_ld32(std::uint32_t) { assert(false); return 0; }
void slow_st32(std::uint32_t, std::uint32_t) { assert(false); }
bool has_code(std::uint32_t);
}

namespace {
using namespace ps2;
constexpr unsigned direct_base = 0x10000, window_base = 0x20000;
unsigned direct_calls = 0, first_calls = 0, second_calls = 0;
void direct(Cpu &c, unsigned entry, unsigned depth) {
    assert(entry == 1 && depth == 3);
    ++direct_calls;
    c.r[2].d[0] = 11;
}
void first(Cpu &c, unsigned entry, unsigned depth) {
    assert(entry == 1 && depth == 4 && c.base == window_base);
    ++first_calls;
    c.r[2].d[0] = 22;
}
void second(Cpu &c, unsigned entry, unsigned depth) {
    assert(entry == 1 && depth == 4 && c.base == window_base);
    ++second_calls;
    c.r[2].d[0] = 33;
}
void enter(unsigned pc, unsigned depth, unsigned value) {
    Cpu c{};
    c.pc = pc;
    dispatch(c, 0, depth);
    assert(c.r[2].d[0] == value && c.pc == pc && halts == 0);
}
}

int main() {
    using namespace ps2;
    const std::array<std::uint16_t, 4> entries{1, 0, 0, 0};
    const UnitInfo main_unit{direct_base, 16, direct, entries.data()};
    register_units(&main_unit, 1);
    enter(direct_base, 3, 11);
    assert(direct_calls == 1 && has_code(direct_base));

    // Both images are compiled offline. A changed image must replace the
    // cached instance, while the restored image must resolve to its own code.
    const UnitInfo first_unit{0, 16, first, entries.data()};
    const UnitInfo second_unit{0, 16, second, entries.data()};
    const std::array<std::uint32_t, 2> first_check{0, 0x12345678};
    const std::array<std::uint32_t, 2> second_check{0, 0x98765432};
    const ModuleInfo modules[]{
        {"first", window_base, 16, first_check.data(), 1, &first_unit, 1},
        {"second", window_base, 16, second_check.data(), 1, &second_unit, 1},
    };
    register_modules(modules, 2);
    st32(window_base, first_check[1]);
    enter(window_base, 4, 22);
    enter(window_base, 4, 22);
    st32(window_base, second_check[1]);
    enter(window_base, 4, 33);
    st32(window_base, first_check[1]);
    invalidate_window_instances(); // the same boundary used by state reload
    enter(window_base, 4, 22);
    assert(first_calls == 3 && second_calls == 1);

    // Covering a window does not authorize an entry absent from its AOT table.
    assert(window_module_in_place(window_base + 4));
    assert(!has_code(window_base + 4));
    Cpu missing{};
    missing.pc = window_base + 4;
    missing.r[31].w[0] = direct_base;
    dispatch(missing, 0, 0);
    assert(halts == 1 && missing.pc == ((window_base + 4) | kUnwind));
    assert(halted_reason.find("missing code") != std::string::npos);
    assert(first_calls == 3 && second_calls == 1);

    // Unknown bytes cannot acquire a native implementation from an old image.
    st32(window_base, 0);
    invalidate_window_instances();
    assert(!has_code(window_base));
    std::puts("PASS static AOT entries, overlay replacement, state reload and missing-code refusal");
}
