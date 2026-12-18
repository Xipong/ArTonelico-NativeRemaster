#include "../fixtures/ram_probe.hpp"
#include "at1_native_strings.hpp"
#include "ps2/memory.hpp"
#include "ps2/mmi.hpp"
#include <algorithm>
#include <array>
#include <cstring>
#include <fstream>
#include <iostream>
#include <random>
#include <stdexcept>
#include <vector>

namespace ps2 {
std::uint8_t g_ram[kRamSize]{}, g_spr[kScratchpadSize]{};

unsigned polls = 0, native_entries = 0, continue_polls = 0;
struct Read {
    unsigned address, bytes;
    std::array<std::uint8_t, 16> value{};
    bool operator==(const Read &) const = default;
};
std::vector<Read> reads;
bool preempt(Cpu &c) {
    ++polls;
    if (continue_polls) {
        --continue_polls;
        c.budget += 23;
        return false;
    }
    return true;
}
void device_read(unsigned address, void *out, unsigned bytes) {
    const auto physical = address & (kRamSize - 1);
    if (physical > kRamSize - bytes) throw std::runtime_error("device read overflow");
    Read read{address, bytes, {}};
    std::memcpy(read.value.data(), g_ram + physical, bytes);
    std::memcpy(out, read.value.data(), bytes);
    reads.push_back(read);
}
std::uint8_t slow_ld8(unsigned address) { std::uint8_t v; device_read(address, &v, 1); return v; }
std::uint64_t slow_ld64(unsigned address) { std::uint64_t v; device_read(address, &v, 8); return v; }
void slow_ld128(unsigned address, Reg128 &out) { device_read(address, &out, 16); }
inline void set32(Reg128 &r, std::uint32_t value) { r.sd[0] = static_cast<std::int32_t>(value); }
void length(Cpu &c, at1_native_strings::Continuation from) {
    ++native_entries;
    at1_native_strings::length(c, from);
}
}
#include "native_strings_aot.inc"

int main(int argc, char **argv) { try {
    using namespace ps2;
    unsigned checks = 0, cases = 0, routed_cases = 0, resumed_cases = 0;
    auto check = [&](bool ok) {
        ++checks;
        if (!ok) throw std::runtime_error("strings check " + std::to_string(checks) + " case " + std::to_string(cases));
    };
    check(argc == 2);
    std::ifstream file(argv[1], std::ios::binary);
    std::vector<std::uint8_t> elf((std::istreambuf_iterator<char>(file)), {});
    const auto word = [&](unsigned p) { std::uint32_t v; std::memcpy(&v, elf.data()+p, 4); return v; };
    for (unsigned i = 0; i < (elf[44] | unsigned(elf[45]) << 8); ++i) {
        const auto p = word(28) + i*32;
        if (word(p) != 1) continue;
        check(word(p+8) + word(p+16) <= kRamSize);
        std::memcpy(g_ram+word(p+8), elf.data()+word(p+4), word(p+16));
    }
    std::mt19937 random(77064);
    std::vector<std::uint8_t> before(kRamSize);
    const auto make_cpu = [&]() {
        Cpu cpu;
        auto *raw = reinterpret_cast<std::uint8_t *>(&cpu);
        for (unsigned i = 0; i < sizeof cpu; ++i) raw[i] = std::uint8_t(random());
        cpu.r[0] = {};
        cpu.r[31].d[0] = 0xdead0000;
        return cpu;
    };
    const auto compare_turn = [&](Cpu &original, Cpu &native, unsigned continuations) {
        reads.clear(); continue_polls = continuations;
        const auto old_polls = polls;
        original_aot::run(original);
        const auto expected_polls = polls-old_polls;
        const auto expected_reads = reads;
        const auto expected_continue = continue_polls;
        reads.clear(); continue_polls = continuations;
        const auto native_polls = polls;
        native_aot::run(native);
        check(polls-native_polls == expected_polls);
        check(continue_polls == expected_continue);
        check(reads == expected_reads);
        check(!std::memcmp(&original, &native, sizeof(Cpu)));
    };
    const auto run = [&](std::uint64_t pointer, unsigned length, int budget, unsigned continuations) {
        ++cases;
        const auto address = static_cast<unsigned>(pointer);
        const bool scratch = (address >> 14) == (kScratchpadBase >> 14);
        auto *memory = scratch ? g_spr : g_ram;
        const auto physical = address & (scratch ? kScratchpadSize-1 : kRamSize-1);
        const auto size = scratch ? kScratchpadSize : kRamSize;
        for (unsigned i = 0; i < length+32 && physical+i < size; ++i)
            memory[physical+i] = std::uint8_t(1+random()%255);
        memory[physical+length] = 0;
        Cpu original = make_cpu();
        original.r[4].d[0] = pointer;
        original.pc = 0x3d7064;
        original.budget = budget;
        Cpu native = original;
        std::copy_n(g_ram, kRamSize, before.begin());
        const std::vector<std::uint8_t> scratch_before(g_spr, g_spr+kScratchpadSize);
        unsigned turns = 0;
        for (;;) {
            compare_turn(original, native, continuations);
            if (original.pc == 0xdead0000) break;
            check(original.pc & kUnwind);
            original.pc &= ~kUnwind; native.pc &= ~kUnwind;
            original.budget = native.budget = int(7+random()%300);
            check(++turns < 2000);
        }
        check(original.r[2].d[0] == length);
        check(std::equal(before.begin(), before.end(), g_ram));
        check(std::equal(scratch_before.begin(), scratch_before.end(), g_spr));
    };
    const unsigned lengths[]{0,1,7,8,15,16,17,31,32,63,255,256,257,1025,4096};
    const int budgets[]{-1,0,1,6,7,8,9,17,32,64,100000};
    for (unsigned offset = 0; offset < 16; ++offset)
        for (auto length : lengths) run(0x1a00000+offset, length, budgets[random()%std::size(budgets)], 0);
    for (auto budget : budgets)
        for (unsigned offset : {0u,1u,8u}) run(0x1a00000+offset, 4096, budget, 0);
    for (unsigned i = 0; i < 200; ++i)
        run(0x1a00000+random()%16, random()%8192, budgets[random()%std::size(budgets)], 0);
    for (unsigned length : {0u,1u,7u,8u,15u,16u,127u}) run(kRamSize-length-1, length, 100000, 0);

    // The old accelerator refused these paths. They now complete in the same
    // native owner, preserving slow-read order and scheduler continuation.
    for (const auto base : {0x1a00000ull, 0x81a00000ull, 0x70000000ull, 0x101a00000ull})
        for (unsigned offset : {0u,1u,8u})
            for (unsigned length : {0u,17u,257u}) {
                ++routed_cases;
                run(base+offset, length, -1, 2);
            }

    // Re-enter every serialized loop directly with deliberately noncanonical
    // register contents. The native owner must not assume an earlier prologue.
    for (const auto pc : {0x3d70dcu, 0x3d7158u, 0x3d7178u})
        for (unsigned fault = 0; fault < 5; ++fault) for (auto budget : {-1,0,8,9,64}) {
            ++cases; ++resumed_cases;
            constexpr unsigned pointer = 0x1a00000;
            std::fill_n(g_ram+pointer, 128, 0xff); g_ram[pointer+64] = 0;
            Cpu original = make_cpu();
            original.pc = pc; original.budget = budget;
            original.r[4].d[0] = pc == 0x3d7158 ? 0x8080808080808080ull : pointer;
            original.r[5].d[0] = pointer; original.r[7].d[0] = pointer;
            original.r[6].d[0] = 0x0101010101010101ull;
            original.r[8].d[0] = original.r[8].d[1] = 0x0101010101010101ull;
            original.r[9].d[0] = original.r[9].d[1] = 0x8080808080808080ull;
            const unsigned pointer_reg = pc == 0x3d7178 ? 4 : 5;
            if (fault == 0) original.r[pointer_reg].d[0] |= 0x100000000ull;
            if (fault == 1) original.r[pointer_reg].d[0] |= 0x80000000ull;
            if (fault == 2) { original.r[0].d[1] = random(); original.r[8].d[0] ^= random(); }
            if (fault == 3) { original.r[6].d[0] ^= random(); original.r[9].d[1] ^= random(); }
            if (fault == 4) original.r[pointer_reg].d[0] += 1;

            Cpu native = original;
            compare_turn(original, native, 2);
        }

    for (unsigned alignment : {0u, 1u, 8u}) {
        const auto start = 0x1a01000u + alignment;
        std::fill_n(g_ram + start, 1024, 0x41);
        g_ram[start + 51] = 0;
        bool late = false;
        publish_ram_probe(start + 128, 1, [&](std::uint8_t *bytes) { *bytes = 0x62; late = true; });
        auto native = make_cpu();
        native.r[4].d[0] = start;
        native.pc = 0x3d7064;
        native.budget = 100000;
        native_aot::run(native);
        check(native.r[2].d[0] == 51 && !late);
        check(ld8(start + 128) == 0x62 && late);

        g_ram[start + 51] = 0x41;
        bool touched = false;
        publish_ram_probe(start + 35, 1, [&](std::uint8_t *bytes) { *bytes = 0; touched = true; });
        native.r[4].d[0] = start;
        native.pc = 0x3d7064;
        native.budget = 100000;
        native_aot::run(native);
        check(native.r[2].d[0] == 35 && touched);
    }
    check(native_entries >= cases && resumed_cases == 75 && routed_cases == 36);
    std::cout << "{\"checks\":" << checks << ",\"cases\":" << cases
              << ",\"native_entries\":" << native_entries << ",\"routed_cases\":" << routed_cases
              << ",\"serialized_continuations_equal\":true,\"ordered_reads_equal\":true,\"game_launched\":false}\n";
} catch (const std::exception &e) { std::cerr << e.what() << '\n'; return 1; } }
