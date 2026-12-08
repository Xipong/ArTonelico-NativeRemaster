#include "at1_hse_timeline.hpp"
#include "ps2/generated.hpp"
#include "ps2/mmi.hpp"

#include <array>
#include <bit>
#include <cassert>
#include <cstdio>
#include <random>

namespace ps2 {
alignas(16) std::uint8_t g_ram[kRamSize], g_spr[kScratchpadSize];
bool preempt(Cpu &) { __builtin_trap(); }
std::uint8_t slow_ld8(std::uint32_t) { __builtin_trap(); }
std::uint16_t slow_ld16(std::uint32_t) { __builtin_trap(); }
std::uint32_t slow_ld32(std::uint32_t) { __builtin_trap(); }
std::uint64_t slow_ld64(std::uint32_t) { __builtin_trap(); }
void slow_st64(std::uint32_t, std::uint64_t) { __builtin_trap(); }
void slow_st32(std::uint32_t, std::uint32_t) { __builtin_trap(); }
void slow_st16(std::uint32_t, std::uint16_t) { __builtin_trap(); }
void slow_ld128(std::uint32_t, Reg128 &) { __builtin_trap(); }
void slow_st128(std::uint32_t, const Reg128 &) { __builtin_trap(); }
void unit_0009(Cpu &c, unsigned entry, unsigned depth) {
    switch (entry) {
    case 129: goto L_00125E80;
    case 134: goto L_0012609C;
    case 140: goto L_001261D8;
    case 141: goto L_00126258;
    case 143: goto L_00126278;
    default: __builtin_trap();
    }
#include "hse_playback_original.inc"
}
}

int main() {
    using namespace ps2;
    namespace hse = ps2::at1_hse_timeline;
    using hse::Action;
    constexpr unsigned actor = 0x1100000, table = 0x1110000, commands = 0x1120000, stack = 0x1130000;
    constexpr std::array<float, 9> speeds{0.f, 0.125f, 0.25f, 0.5f, 0.9f, 1.f, 1.25f, 2.f, 3.75f};
    using Native = void (*)(Cpu &);
    constexpr std::array<Native, 5> modes{
        hse::run<Action::tick>, hse::run<Action::reverse_tick>, hse::run<Action::rewind>,
        hse::run<Action::select_animation>, hse::run<Action::select_cel>};
    constexpr std::array<unsigned, 5> entries{129, 134, 140, 141, 143};
    std::mt19937 rng(0x125e80);
    st32(actor + 8, table);
    for (unsigned sample = 0; sample < 24000; ++sample) {
        const unsigned count = 1 + rng() % 30;
        const unsigned clip = rng() % 4;
        const auto address = table + 20 * clip;
        st8(address, count);
        st32(address + 4, commands);
        for (unsigned i = 0; i < count; ++i) {
            std::uint16_t duration = rng() % 5 == 0 ? 1 + rng() % 240 : 0;
            if (sample % 43 == 0 && i == count - 1) duration = 65535;
            st16(commands + 10 * i + 2, duration);
        }
        hse::publish(address);
        const auto initial_clip = sample % 13 ? std::int16_t(clip) : std::int16_t(-1);
        const auto initial_cel = std::uint16_t(rng() % count);
        const auto initial_time = sample % 59 ? std::int16_t(rng() % 30 - 2) : std::int16_t(32767);
        const unsigned flags = rng() % 256;
        st32(actor + 48, std::bit_cast<std::uint32_t>(speeds[sample % speeds.size()]));
        st16(actor + 124, initial_clip);
        st16(actor + 126, initial_cel);
        st16(actor + 128, initial_time);
        st32(actor + 148, flags);
        Cpu input{};
        input.r[4].w[0] = actor;
        input.r[29].w[0] = stack;
        input.r[31].w[0] = 0x123456;
        input.budget = 5000;
        input.fcr31 = sample % 3 ? 0 : kFpuCondition;
        const unsigned action = sample % modes.size();
        input.r[5].sd[0] = action == 3 ? clip : static_cast<std::int64_t>(rng() % (count + 4)) - 2;
        auto source = input, native = input;
        unit_0009(source, entries[action], 0);
        const auto animation = ld16(actor + 124);
        const auto cel = ld16(actor + 126);
        const auto time = ld16(actor + 128);
        const auto appearance = ld32(actor + 148);
        st16(actor + 124, initial_clip);
        st16(actor + 126, initial_cel);
        st16(actor + 128, initial_time);
        st32(actor + 148, flags);
        modes[action](native);
        if (native.pc != source.pc || native.budget != source.budget || native.fcr31 != source.fcr31 ||
            ld16(actor + 124) != animation || ld16(actor + 126) != cel || ld16(actor + 128) != time ||
            ld32(actor + 148) != appearance) {
            std::fprintf(stderr,
                "sample %u mode %u count %u initial %d/%u/%d flags %x: "
                "source %u/%u/%d flags %x fcr %x clocks %d, native %u/%u/%d flags %x fcr %x clocks %d\n",
                sample, action, count, initial_clip, initial_cel, initial_time, flags,
                animation, cel, std::int16_t(time), appearance, source.fcr31, 5000 - source.budget,
                ld16(actor + 124), ld16(actor + 126), std::int16_t(ld16(actor + 128)),
                ld32(actor + 148), native.fcr31, 5000 - native.budget);
            return 1;
        }
    }
    // A group import consumes its exact part rows, not an unrelated pending
    // framebuffer. A truly overlapping write must still affect the decode.
    constexpr unsigned counts = 0x1140000, parts = 0x1140010, row = 0x1140100;
    st16(commands, 0);
    st8(counts, 2);
    st32(parts, row);
    st16(row + 4, 17);
    bool next_row_materialized = false;
    defer_ram_write(row + 56, 1, [&](std::uint8_t *bytes) {
        bytes[0] = 0x91;
        next_row_materialized = true;
    });
    hse::Timeline disjoint(commands, 1, counts, parts, 1);
    auto group = disjoint.group(disjoint[0]);
    assert(group && group->size() == 2 && (*group)[0].x == 17);
    assert((*group)[1].offset == row + 28 && !next_row_materialized);
    assert(ld8(row + 56) == 0x91 && next_row_materialized);
    defer_ram_write(row + 28 + 4, 1, [](std::uint8_t *bytes) { bytes[0] = 99; });
    hse::Timeline overlap(commands, 1, counts, parts, 1);
    group = overlap.group(overlap[0]);
    assert(group && (*group)[1].x == 99);
    assert(!hse::loaded.empty());
    hse::reset();
    assert(hse::loaded.empty());
    std::puts("HSE timeline: 24000 retail transitions");
}
