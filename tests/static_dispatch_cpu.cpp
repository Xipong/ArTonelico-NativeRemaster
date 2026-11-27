#include "ps2/generated.hpp"
#include "ps2/system.hpp"
#include "dispatch_cache.hpp"

#include <array>
#include <cassert>
#include <chrono>
#include <cstdio>
#include <string>
#include <string_view>
#include <vector>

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

void main_entry(Cpu &c, unsigned entry, unsigned depth) {
    c.r[2].d[0] += entry * 32u + depth;
    c.budget -= entry;
    c.pc = c.r[31].w[0] | kUnwind;
}

void check_main_units() {
    constexpr unsigned base = 0x30000, stride = 1u << 14;
    std::array<std::uint16_t, stride / 4> a{}, b{};
    a.front() = 1;
    a.back() = 2;
    b.front() = 3;
    // Input order is immaterial. Slot 1 is empty; slot 2 contains a real
    // entry at its lower boundary.
    const UnitInfo units[]{
        {base + 2 * stride, stride, main_entry, b.data()},
        {base, stride, main_entry, a.data()},
    };
    register_units(units, 2);
    assert(has_code(base) && has_code(base + stride - 4) && has_code(base + 2 * stride));
    assert(!has_code(base - 4) && !has_code(base + 4));
    assert(!has_code(base + stride) && !has_code(base + 3 * stride));

    Cpu c{};
    c.base = 99;
    c.r[31].w[0] = base;
    c.budget = 10;
    call(c, base + stride - 4, 7);
    assert(c.r[2].d[0] == 71 && c.budget == 8 && c.base == 99 && c.pc == (base | kUnwind));
    dispatch(c, 0, 7);
    assert(c.r[2].d[0] == 71 && c.budget == 8 && c.pc == (base | kUnwind));
    call(c, base + 2 * stride, kMaxDepth);
    assert(c.r[2].d[0] == 71 && c.budget == 8 && c.pc == base + 2 * stride);
    dispatch(c, 0, 0);
    assert(c.r[2].d[0] == 167 && c.budget == 5 && c.base == 99 && c.pc == (base | kUnwind));
    for (unsigned pc : {kHandlerReturn, kIdle}) {
        call(c, pc, 0);
        assert(c.pc == pc && c.budget == 5 && c.r[2].d[0] == 167 && halts == 0);
    }

    constexpr std::array<std::uint16_t, 3> compact{4, 0, 5};
    const UnitInfo other[]{
        {base + 24, 12, main_entry, compact.data()},
        {base + 12, 12, main_entry, compact.data()},
    };
    register_units(other, 2);
    assert(!has_code(base) && !has_code(base + 2 * stride));
    assert(has_code(base + 20) && has_code(base + 24) && !has_code(base + 36));
    call(c, base + 20, 0);
    assert(c.r[2].d[0] == 327 && c.budget == 0 && c.pc == (base | kUnwind));
    register_units(other, 0);
    assert(!has_code(base + 20) && !has_code(base + 24));
}

// A synthetic entry stream with the production directory dimensions, not a
// gameplay trace. All inputs and checks are outside the timed lookup loop.
template <bool IndirectCall>
void benchmark() {
    constexpr unsigned base = 0x100000, stride = 1u << 14, slots = 184;
    constexpr unsigned trace_size = 32768, rounds = 256, depth = 7;
    std::vector<std::array<std::uint16_t, stride / 4>> entries(slots);
    std::vector<UnitInfo> units;
    for (unsigned slot = 0; slot < slots; ++slot) {
        if (slot % 25 != 24)
            units.push_back({base + slot * stride, stride, main_entry, entries[slot].data()});
    }
    std::array<unsigned, trace_size> trace;
    std::uint32_t rng = 1;
    std::uint64_t id_sum = 0;
    for (auto &pc : trace) {
        rng = rng * 1664525u + 1013904223u;
        const unsigned slot = (units[(rng >> 16) % units.size()].base - base) / stride;
        rng = rng * 1664525u + 1013904223u;
        const unsigned word = (rng >> 16) % (stride / 4);
        const auto id = static_cast<std::uint16_t>(1 + (word + slot) % 128);
        pc = base + slot * stride + word * 4u;
        entries[slot][word] = id;
        id_sum += id;
    }
    register_units(units.data(), static_cast<unsigned>(units.size()));
    auto run = [&](unsigned n) {
        Cpu c{};
        c.base = 99;
        c.r[31].w[0] = base;
        for (unsigned i = 0; i < n; ++i) {
            for (unsigned pc : trace) {
                if constexpr (IndirectCall) call(c, pc, depth);
                else { c.pc = pc; dispatch(c, 0, depth); }
            }
        }
        return c;
    };
    run(2);
    const auto start = std::chrono::steady_clock::now();
    const Cpu c = run(rounds);
    const auto stop = std::chrono::steady_clock::now();
    assert(c.r[2].d[0] == (id_sum * 32 + trace_size * depth) * rounds);
    assert(c.budget == -static_cast<std::int32_t>(id_sum * rounds));
    assert(c.base == 99 && c.pc == (base | kUnwind) && halts == 0);
    std::printf("%.5f\n", std::chrono::duration<double, std::nano>(stop - start).count() / (rounds * trace_size));
}
}

int main(int argc, char **argv) {
    using namespace ps2;
    if (argc == 2 && std::string_view(argv[1]) == "bench-dispatch") {
        benchmark<false>();
        return 0;
    }
    if (argc == 2 && std::string_view(argv[1]) == "bench-call") {
        benchmark<true>();
        return 0;
    }
    assert(argc == 1);
    check_main_units();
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
