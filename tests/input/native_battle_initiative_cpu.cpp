#include "at1_battle_initiative_source.hpp"
#include "ps2/generated.hpp"
#include "ps2/state.hpp"

#include <cstring>
#include <fstream>
#include <iostream>
#include <vector>

namespace ps2 {
alignas(16) std::uint8_t g_ram[kRamSize]{};
alignas(16) std::uint8_t g_spr[kScratchpadSize]{};
#define LOAD(N, T) T slow_ld##N(std::uint32_t) { throw std::runtime_error("unexpected IO load"); }
LOAD(8, std::uint8_t) LOAD(16, std::uint16_t) LOAD(32, std::uint32_t) LOAD(64, std::uint64_t)
#define STORE(N, T) void slow_st##N(std::uint32_t, T) { throw std::runtime_error("unexpected IO store"); }
STORE(8, std::uint8_t) STORE(16, std::uint16_t) STORE(32, std::uint32_t) STORE(64, std::uint64_t)
void bad_entry(Cpu &, unsigned) { throw std::runtime_error("unexpected source entry"); }
void breakpoint(Cpu &, unsigned) { throw std::runtime_error("unexpected breakpoint"); }
void dispatch(Cpu &, unsigned, unsigned) { throw std::runtime_error("unexpected indirect call"); }
bool preempt(Cpu &) { throw std::runtime_error("unexpected preemption"); }
}

using namespace ps2;
namespace initiative = ps2::at1_battle_initiative;
namespace targets = ps2::at1_battle_targets;
constexpr auto B = 0x1000000u, Q = B + initiative::queue_offset;
constexpr auto SeedBase = 0x910000, Seed = SeedBase + 168;
constexpr auto Sprite = 0x4a33d8u;
constexpr auto Button = 0x00ae0000 - 5592;
std::vector<std::array<std::uint32_t, 4>> calls;

void check(bool value, const char *why) { if (!value) throw std::runtime_error(why); }
void finish(Cpu &c) { c.pc = c.r[31].w[0]; }
void battle_update(Cpu &c) {
    calls.push_back({0x1d00c4, c.r[4].w[0]});
    finish(c);
}
void unit_0001(Cpu &c, unsigned entry, unsigned) {
    check(entry == 391, "battle input service");
    calls.push_back({entry});
    finish(c);
}
void unit_0004(Cpu &c, unsigned entry, unsigned) {
    check(entry == 253, "gauge tint service");
    calls.push_back({entry, c.r[4].w[0], c.r[5].w[0], c.r[6].w[0]});
    finish(c);
}
void unit_0006(Cpu &c, unsigned entry, unsigned) {
    check(entry == 77, "gauge sprite service");
    const auto descriptor = c.r[5].w[0];
    calls.push_back({descriptor, c.r[6].w[0], c.r[7].w[0],
        descriptor == Sprite ? (ld16(Sprite + 8) << 16 | ld32(Sprite + 68)) : 0u});
    finish(c);
}
void unit_001F(Cpu &c, unsigned entry, unsigned) {
    check(entry == 203 || entry == 206 || entry == 209 || entry == 226, "initiative widget service");
    const bool coordinates = entry == 206 || entry == 226;
    calls.push_back({entry, c.r[4].w[0], coordinates ? c.r[5].w[0] : 0u,
                     coordinates ? c.r[6].w[0] : 0u});
    if (coordinates) calls.push_back({c.r[7].w[0]});
    if (entry == 226) calls.push_back({ld16(Sprite + 8), ld32(Sprite + 68)});
    finish(c);
}
void unit_0033(Cpu &c, unsigned entry, unsigned) {
    check(entry == 436, "battle task check");
    set32(c.r[2], 0);
    calls.push_back({entry});
    finish(c);
}
void unit_0036(Cpu &c, unsigned entry, unsigned) {
    check(entry == 6, "forced actor portrait service");
    set32(c.r[2], 79);
    calls.push_back({entry, c.r[4].w[0]});
    finish(c);
}

#include "sources.hpp"

auto &timeline() { return initiative::encounter.require(Q); }

unsigned sequence;

int invoke(UnitFn unit, unsigned entry, int a1, int a2, int a3, unsigned a0) {
    Cpu cpu{};
    cpu.budget = 80000;
    cpu.r[4].d[0] = a0;
    cpu.r[5].sd[0] = a1;
    cpu.r[6].sd[0] = a2;
    cpu.r[7].sd[0] = a3;
    cpu.r[29].d[0] = 0x1f00000;
    cpu.r[31].d[0] = 0x55555550;
    unit(cpu, entry, 0);
    check(cpu.pc == 0x55555550 && cpu.r[29].w[0] == 0x1f00000, "initiative caller continuation");
    return cpu.r[2].sw[0];
}

void compare() {
    check(timeline().size() == ld32(Q + 828), "initiative row count");
    check(timeline().acting() == std::int32_t(ld32(Q + 836)), "selected actor");
    for (unsigned i = 0; i < timeline().size(); ++i) {
        const auto &row = timeline().row(i);
        const std::int32_t fields[]{row.remaining, row.actions, row.actor, row.portrait,
            row.icon.x, row.icon.y, row.icon.destination_x, row.icon.destination_y, row.icon.alternate};
        for (unsigned j = 0; j < std::size(fields); ++j) {
            if (std::int32_t(ld32(Q + i * 36 + j * 4)) != fields[j]) {
                std::cerr << "operation " << sequence << ", row " << i << ", field " << j
                          << ": retail " << std::int32_t(ld32(Q + i * 36 + j * 4))
                          << ", native " << fields[j] << '\n';
                throw std::runtime_error("initiative timing, order or UI position diverged");
            }
        }
    }
}

void paired(unsigned entry, int a1 = 0, int a2 = 0, int a3 = 0, bool returns = false) {
    sequence = entry;
    calls.clear();
    const auto saved_seed = ld64(Seed);
    const auto saved_flags = ld64(Q + 2608);
    const auto input = entry == entry_1e6cd8 || entry == entry_1e7598;
    const auto old = invoke(retail::unit_0039, entry, input ? Q : a1, a2, a3, input ? 0xade9c0 : Q);
    const auto emitted = calls;
    const auto seed = ld64(Seed);
    const auto flags = ld64(Q + 2608);
    std::array<std::uint8_t, 848> reservation;
    std::memcpy(reservation.data(), g_ram + Q, reservation.size());
    st64(Seed, saved_seed);
    st64(Q + 2608, saved_flags);
    calls.clear();
    const auto actual = invoke(native::unit_0039, entry, input ? Q : a1, a2, a3, input ? 0xade9c0 : Q);
    check(!returns || actual == old, "initiative query result");
    check(seed == ld64(Seed), "shared RNG ordering");
    if (flags != ld64(Q + 2608) || calls != emitted) {
        std::cerr << "operation " << entry << " flags " << flags << '/' << ld64(Q + 2608) << '\n';
        for (auto *events : {&emitted, static_cast<const decltype(calls) *>(&calls)}) {
            std::cerr << "calls:";
            for (const auto &event : *events)
                std::cerr << " [" << event[0] << ',' << event[1] << ',' << event[2] << ',' << event[3] << ']';
            std::cerr << '\n';
        }
        throw std::runtime_error("initiative UI or script service order");
    }
    check(std::memcmp(reservation.data(), g_ram + Q, reservation.size()) == 0, "native initiative wrote guest reserve");
    compare();
}

void begin() {
    std::memset(g_ram + B, 0, targets::battle_size);
    st32(initiative::battle_pointer, B);
    st32(0x8fb7f8, SeedBase);
    st64(Seed, 0x5248a1be62d1e6ffull);
    initiative::encounter.clear();
    initiative::encounter.begin(B);
    paired(entry_1e69ec);
}

void initial(unsigned count) {
    begin();
    for (unsigned i = 0; i < count; ++i) {
        const auto actor = targets::combatant_address(B, i);
        st8(actor + 35817, 1);
        st32(actor + 36, 100 + i);
        st32(actor + 32, i % 2);
        st8(actor + 0x8000 + 3047, i == 2);
        st32(actor + 72, i % 3 == 1 ? 12000 : 34 - int(i % 5));
        st32(actor + 160, i % 7);
        if (i % 3 == 2) st32(actor + 336, static_cast<std::uint32_t>(-1000));
        const auto retail_priority = invoke(unit_0035, 309, 7, 0, 0, actor);
        const auto native_priority = initiative::initial_priority(actor);
        if (retail_priority != native_priority) {
            std::cerr << "combatant " << i << ": retail priority " << retail_priority
                      << ", native priority " << native_priority << '\n';
            throw std::runtime_error("opening initiative priority");
        }
        paired(entry_1e6f20, 100 + i, 9 + i, 0, true);
    }
    paired(entry_1e7710);
    paired(entry_1e7b98, 1);
    paired(entry_1e74f8);
}

int main(int argc, char **argv) {
    try {
        check(argc == 2, "retail ELF path");
        std::ifstream source(argv[1], std::ios::binary);
        const std::vector<char> image((std::istreambuf_iterator<char>(source)), {});
        check(image.size() == 9974324, "retail ELF size");
        std::memcpy(g_ram + 0x100000, image.data() + 0x1000, 9938616);
        for (unsigned count = 0; count <= initiative::capacity; ++count) initial(count);

        begin();
        for (unsigned i = 0; i < 5; ++i) {
            const auto actor = targets::combatant_address(B, i);
            st32(actor + 36, 100 + i);
            st8(actor + 35817, 1);
            st16(actor + 642, i == 4 ? std::uint16_t(-1) : i % 2);
            paired(entry_1e6f20, 100 + i, i, 5, true);
        }
        paired(entry_1e7bf4, 1);
        paired(entry_1e74f8);
        paired(entry_1e7934, 103, 1, 0, true);
        paired(entry_1e799c, 100, -3, 0, true);
        paired(entry_1e74e0);
        paired(entry_1e7588, 0, 0, 0, true);
        paired(entry_1e7a0c, 100, 0, 0, true);
        paired(entry_1e7b18, 100);
        paired(entry_1e7b58, 100, 0, 0, true);
        paired(entry_1e7c6c, 5);
        paired(entry_1e7d68, 100);
        st64(Q + 2608, 1);
        for (unsigned i = 0; i < 10; ++i) {
            paired(entry_1e6b34);
            paired(entry_1e6cd8);
        }
        paired(entry_1e7da4);
        paired(entry_1e7c4c);
        paired(entry_1e7590, 103);
        paired(entry_1e7588, 0, 0, 0, true);
        paired(entry_1e7598);
        st32(Button + 8, 4);
        paired(entry_1e7598);
        st32(Button + 8, 0);
        const auto forced = targets::combatant_address(B, 5);
        st16(B + targets::combatant_count, 6);
        st32(forced + 36, 110);
        st8(forced + 35815, 1);
        st8(forced + 35817, 1);
        st64(Q + 2608, 10);
        paired(entry_1e7598);
        check(timeline().acting() == 110 && timeline().time(110) == 0, "forced actor sequence");
        paired(entry_1e720c, 101, 401, 0, true);
        paired(entry_1e70f4, 102, 0, 0, true);
        paired(entry_1e7050, 401, 0, 0, true);

        state::Writer output;
        initiative::encounter.state(output, B);
        initiative::encounter.end(B);
        check(initiative::encounter.acting(B) == -1, "encounter retirement");
        state::Reader input(output.out.data(), output.out.size());
        initiative::encounter.state(input, B);
        compare();
        initiative::encounter.end(B);
        initiative::encounter.begin(B);
        check(timeline().size() == 0, "reused encounter inherited old orders");
        return 0;
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
