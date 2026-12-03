#include "at1_battle_targets_source.hpp"
#include "ps2/generated.hpp"
#include "ps2/state.hpp"

#include <bit>
#include <cstring>
#include <fstream>
#include <iostream>

namespace ps2 {
alignas(16) std::uint8_t g_ram[kRamSize]{};
alignas(16) std::uint8_t g_spr[kScratchpadSize]{};

#define LOAD(N, T) T slow_ld##N(std::uint32_t) { throw std::runtime_error("unexpected IO load"); }
LOAD(8, std::uint8_t) LOAD(16, std::uint16_t) LOAD(32, std::uint32_t) LOAD(64, std::uint64_t)
#define STORE(N, T) void slow_st##N(std::uint32_t, T) { throw std::runtime_error("unexpected IO store"); }
STORE(8, std::uint8_t) STORE(16, std::uint16_t) STORE(32, std::uint32_t) STORE(64, std::uint64_t)
void bad_entry(Cpu &, unsigned) { throw std::runtime_error("unexpected entry"); }
void breakpoint(Cpu &, unsigned) { throw std::runtime_error("unexpected breakpoint"); }
void dispatch(Cpu &, unsigned, unsigned) { throw std::runtime_error("unexpected indirect call"); }
bool preempt(Cpu &) { throw std::runtime_error("unexpected preemption"); }
}

using namespace ps2;
namespace targets = ps2::at1_battle_targets;
using targets::Id;
using targets::Order;

std::vector<unsigned> sound_ids;
void unit_0011(Cpu &c, unsigned entry, unsigned) {
    if (entry != 309) throw std::runtime_error("unexpected audio service");
    sound_ids.push_back(c.r[4].w[0]);
    c.pc = c.r[31].w[0];
}
void unit_0039(Cpu &c, unsigned entry, unsigned) {
    if (entry != 383) throw std::runtime_error("unexpected initiative service");
    set32(c.r[2], ld32(c.r[4].w[0] + 836));
    c.pc = c.r[31].w[0];
}
void unit_0044(Cpu &, unsigned, unsigned) { throw std::runtime_error("unexpected status service"); }

#include "sources.hpp"

constexpr unsigned B = 0x1000000, T = B + targets::guest_plan_offset;
constexpr unsigned rng_base = 0x900000 + 0x800, seed = rng_base + 168;
constexpr unsigned cursor = 0xe20000, crossed = T + 128;
constexpr unsigned build_entry = 232, focus_entry = 319, input_entry = 322, random_entry = 296;
constexpr unsigned reset_entry = 222, next_entry = 230, append_entry = 294;

void check(bool value, const char *what) {
    if (!value) throw std::runtime_error(what);
}

int invoke(UnitFn unit, unsigned entry, int a1 = 0, unsigned a0 = T) {
    Cpu cpu{};
    cpu.budget = 80000;
    cpu.r[4].d[0] = a0;
    cpu.r[5].sd[0] = a1;
    cpu.r[29].d[0] = 0x1f00000;
    cpu.r[31].d[0] = 0x55555550;
    unit(cpu, entry, 0);
    check(cpu.pc == 0x55555550 && cpu.r[29].w[0] == 0x1f00000, "battle caller continuation");
    return cpu.r[2].sw[0];
}

auto &plan() { return targets::encounter.require(T); }

void compare_list(std::span<const Id> list, unsigned count_offset, unsigned ids_offset) {
    check(list.size() == ld16(T + count_offset), "battle target list count");
    for (unsigned i = 0; i < list.size(); ++i)
        check(list[i] == Id(ld16(T + ids_offset + 2*i)), "battle target list order");
}

void compare_plan() {
    compare_list(plan().ordered(Order::ascending_x), 84, 4);
    compare_list(plan().ordered(Order::descending_z), 86, 44);
    compare_list(plan().committed(), 104, 88);
    check(plan().ordinal(Order::ascending_x) == Id(ld16(T)) &&
          plan().ordinal(Order::descending_z) == Id(ld16(T + 2)), "battle target focus");
}

void fixture(unsigned kind, int side) {
    targets::encounter.clear();
    targets::begin(B);
    st32(targets::battle_pointer, B);
    st32(B + 0xcd224, 77); // Retail turn reader in the oracle.
    at1_battle_initiative::encounter.clear();
    at1_battle_initiative::encounter.begin(B);
    at1_battle_initiative::encounter.require(B + at1_battle_initiative::queue_offset).force(77);
    st16(B + targets::combatant_count, 7);
    for (unsigned slot = 0; slot < 7; ++slot) {
        const auto address = targets::combatant_address(B, slot);
        const bool opponent = slot >= 4;
        st32(address + 32, opponent ? side ^ 1 : side);
        st32(address + 36, slot ? 200 + slot : 77);
        st32(address + 512, std::bit_cast<unsigned>(float(slot % 3)));
        st32(address + 520, std::bit_cast<unsigned>(float(slot % 3)));
        for (auto offset : {35792u, 35793u, 35817u})
            st8(address + offset, 1);
        for (auto offset : {35795u, 35797u, 35798u, 35799u})
            st8(address + offset, kind == 5 && opponent);
        st8(address + 35815, (kind == 1 && opponent) || slot == 1 || slot == 4);
        if (kind == 2 && slot == 4) st32(address + 36, 0xffffffffu);
        if (kind == 3 && slot != 0) st8(address + 35793, 0);
        if (slot == 2 || (kind == 4 && opponent)) st8(address + 35792, 0);
    }
    st32(0xadea30, 0);
    st32(0xadea28, 0);
    for (auto offset : {24u, 26u, 28u, 30u}) st16(0xadea28 + offset, 0);
    st32(0x8fb7f8, rng_base);
    st32(crossed, 0x41200000);
}

void setup(int mode) {
    invoke(retail::unit_0038, build_entry, mode);
    std::array<std::uint8_t, 108> unchanged{};
    std::copy_n(g_ram + T, unchanged.size(), unchanged.begin());
    invoke(native::unit_0038, build_entry, mode);
    check(std::equal(unchanged.begin(), unchanged.end(), g_ram + T), "old battle tables were written");
    check(ld32(crossed) == 0x41200000, "target plan overran into its neighbor");
    compare_plan();
}

void compare_input(unsigned pressed, unsigned held, bool repeat) {
    st32(0xadea30, pressed);
    st32(0xadea28, held);
    for (auto offset : {24u, 26u, 28u, 30u}) st16(0xadea28 + offset, repeat ? 16 : 0);
    sound_ids.clear();
    const auto old_result = invoke(retail::unit_0038, input_entry);
    const auto old_sounds = sound_ids;
    sound_ids.clear();
    check(invoke(native::unit_0038, input_entry) == old_result, "target input result (confirm/cancel/movement/chord)");
    check(sound_ids == old_sounds, "target input sound chronology");
    compare_plan();
}

void compare_random(unsigned filtered, std::uint64_t state) {
    st64(seed, state);
    invoke(retail::unit_0038, random_entry, filtered);
    const auto old = ld64(seed);
    st64(seed, state);
    invoke(native::unit_0038, random_entry, filtered);
    if (ld64(seed) != old) {
        std::cerr << "RNG filtered " << filtered << " seed " << std::hex << state
                  << " left " << old << " retail, " << ld64(seed) << " native, multiplier "
                  << ld64(0xa75fc0) << '\n';
        throw std::runtime_error("random selection changed the shared RNG stream");
    }
    compare_plan();
}

void compare_committed() {
    const auto id = plan().committed_at(0);
    if (id >= 0)
        st8(targets::resolve(B, id) + 35817, 0);
    for (unsigned i = 0; i <= plan().committed().size(); ++i) {
        st32(cursor, i);
        int old = invoke(retail::unit_0038, next_entry, cursor);
        unsigned old_cursor = ld32(cursor);
        st32(cursor, i);
        check(invoke(native::unit_0038, next_entry, cursor) == old && ld32(cursor) == old_cursor,
              "committed iterator advance/resolution after actor removal");
    }
}

void checkpoint_lifecycle() {
    fixture(0, 0);
    setup(1);
    const Id selected = plan().selected();
    plan().append(targets::no_target);
    plan().append(203);
    state::Writer output;
    targets::encounter.state(output, B);
    try {
        targets::begin(B + 16);
        throw std::logic_error("overlapping encounter accepted");
    } catch (const std::runtime_error &) {}
    check(!targets::encounter.find(T + 2) && !targets::encounter.find(0), "invalid battle target address resolves");
    try {
        targets::encounter.end(B + 16);
        throw std::logic_error("foreign allocation released battle plan");
    } catch (const std::runtime_error &) {}
    check(targets::encounter.find(T), "foreign release retired the active battle plan");
    targets::encounter.end(B);
    check(!targets::encounter.find(T), "retired battle plan resolves");
    state::Reader input(output.out.data(), output.out.size());
    targets::encounter.state(input, B);
    check(plan().committed().size() == 2 && plan().committed_at(1) == 203 &&
          plan().actor() == 77 && plan().selected() == selected, "checkpoint lost battle target selection");
    targets::encounter.clear();
    targets::begin(B);
    check(plan().ordered(Order::ascending_x).empty() && plan().committed().empty(), "reused allocation restored old targets");
}

int main(int argc, char **argv) {
    try {
        check(argc == 2, "retail ELF path");
        std::ifstream source(argv[1], std::ios::binary);
        const std::vector<char> image((std::istreambuf_iterator<char>(source)), {});
        check(image.size() == 9974324, "retail ELF size");
        std::memcpy(g_ram + 0x100000, image.data() + 0x1000, 9938616);
        for (unsigned kind = 0; kind <= 5; ++kind) {
            for (int side : {0, 1}) for (int mode = -1; mode <= 11; ++mode) {
                fixture(kind, side);
                setup(mode);
                for (int id : {77, 201, 202, 203, 204, 205, 206, -1, 999}) {
                    invoke(retail::unit_0038, focus_entry, id);
                    invoke(native::unit_0038, focus_entry, id);
                    compare_plan();
                }
                for (unsigned button : {0u, 0x10u, 0x20u, 0x40u, 0x80u, 0x50u, 0xa0u, 0x2000u, 0x4000u, 0x6000u})
                    for (unsigned held : {0u, 0x10u, 0x20u, 0x40u, 0x80u, 0xf0u})
                        for (bool repeat : {false, true}) compare_input(button, held, repeat);
                compare_committed();
            }
        }
        for (auto kind : {0u, 3u, 5u}) for (unsigned filtered : {0u, 1u}) {
            fixture(kind, 0);
            setup(0);
            compare_random(filtered, 0x5248a1be62d1e6ffull);
            compare_random(filtered, 0x9388b5fe89239fbfull);
            invoke(retail::unit_0038, append_entry, -1);
            invoke(native::unit_0038, append_entry, -1);
            compare_plan();
            compare_committed();
            invoke(retail::unit_0038, reset_entry);
            invoke(native::unit_0038, reset_entry);
            compare_plan();
        }
        checkpoint_lifecycle();
        return 0;
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
