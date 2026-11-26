#pragma once

#include "ps2/generated.hpp"
#include <algorithm>
#include <bit>

namespace ps2::at1_item_effects {
namespace detail {
inline constexpr std::uint32_t actors = 0xd03c70;
inline constexpr std::uint32_t actor_stride = 228;
inline constexpr std::uint32_t inventory = 0xd26fb0;
inline constexpr unsigned item_count = 925;
inline constexpr std::uint32_t stack_floor = 0x1000000;

inline bool stack_frame(const Cpu &cpu, unsigned above, unsigned below = 0) {
    const auto address = cpu.r[29].d[0];
    return address >= stack_floor + below && address <= kRamSize - above && !(address & 7);
}

// Exact original bodies are pinned by the AOT producer. These live probes
// also refuse a different loaded game or replacement of the entry points.
inline bool code_at(unsigned address, std::uint32_t instruction) {
    return load<std::uint32_t>(PS2_RAM + address) == instruction;
}

inline std::int16_t signed_half(std::uint16_t value) {
    return std::bit_cast<std::int16_t>(value);
}

inline void restore(Cpu &cpu, unsigned first, unsigned last, unsigned link, unsigned size) {
    const auto stack = cpu.r[29].w[0];
    for (unsigned reg = first; reg <= last; ++reg)
        cpu.r[reg].d[0] = ld64(stack + (reg - first) * 8u);
    cpu.r[31].d[0] = ld64(stack + link);
    cpu.pc = cpu.r[31].w[0];
    set32(cpu.r[29], stack + size);
}
}

// The original lookup supplies two effect records. Accumulate both HP ranges
// and return through the same frame; the caller still draws a random amount.
inline bool healing_range(Cpu &cpu) {
    const auto definition = cpu.r[2].d[0];
    const auto output = cpu.r[16].d[0];
    if (g_watch_on || cpu.budget < 22 || !detail::stack_frame(cpu, 16) ||
        definition < 0x100000 || definition > kRamSize - 16 || (definition & 1) ||
        output < detail::stack_floor || output > kRamSize - 8 || (output & 3) ||
        (output < definition + 16 && definition < output + 8) ||
        !detail::code_at(0x327da0, 0xae000000u))
        return false;

    const auto source = static_cast<std::uint32_t>(definition);
    const auto destination = static_cast<std::uint32_t>(output);
    std::int32_t low = 0, high = 0, previous_high = 0;
    int cost = 22;
    bool matched = false;
    for (unsigned i = 0; i < 2; ++i) {
        const auto record = source + i * 8;
        if (ld16(record) == 0) {
            previous_high = high;
            low += detail::signed_half(ld16(record + 2));
            high += detail::signed_half(ld16(record + 4));
            cost += 8;
            matched = true;
        }
    }
    if (cpu.budget < cost)
        return false;

    st32(destination, static_cast<std::uint32_t>(low));
    st32(destination + 4, static_cast<std::uint32_t>(high));
    cpu.r[12].d[0] = 2;
    cpu.r[13].d[0] = source + 8;
    if (matched)
        cpu.r[14].sd[0] = previous_high;
    cpu.r[15].d[0] = 0;
    cpu.budget -= cost;
    detail::restore(cpu, 16, 16, 8, 16);
    return true;
}

// Actor lookup and the outer frame are already complete. HP and MP use a
// signed halfword addition, form-specific limits, then the actor's live max.
// Within the admitted call depth, the original getters return without checking
// the budget. An exhausted slice must still complete and charge their cost.
inline bool apply_vital_delta(Cpu &cpu, unsigned depth) {
    const auto actor = cpu.r[18].d[0];
    const auto vital = cpu.r[17].d[0];
    const auto actor_record = detail::actors + actor * detail::actor_stride;
    if (g_watch_on || depth >= kMaxDepth - 1 ||
        actor >= 197 || vital > 1 || cpu.r[2].d[0] != actor_record ||
        !detail::stack_frame(cpu, 64, 16) ||
        !detail::code_at(0x184ff4, 0x2e2f0028u) ||
        !detail::code_at(0x184e40, 0x27bdfff0u) ||
        !detail::code_at(0x18496c, 0x27bdfff0u) ||
        !detail::code_at(0x1849d4, 0x27bdfff0u))
        return false;

    const auto current = static_cast<std::uint32_t>(actor_record + 2 + vital * 2);
    const auto maximum = current + 42;
    const auto delta = cpu.r[16].w[0];
    auto value = detail::signed_half(static_cast<std::uint16_t>(ld16(current) + delta));
    const bool alternate = actor == 1 || actor == 2 || actor == 7;
    const auto limits_table = (alternate ? 0x6ee938u : 0x6ee898u) + static_cast<unsigned>(vital) * 2;
    const auto lower = actor < 8 ? detail::signed_half(ld16(limits_table + 80)) : 0;
    const auto upper = actor < 8 ? detail::signed_half(ld16(limits_table)) : 0;
    const auto live_max = detail::signed_half(ld16(maximum));
    // Preserve the original order, including its lower-limit short circuit.
    const bool below = value < lower;
    const bool above = !below && value > upper;
    value = static_cast<std::int16_t>(below ? lower : std::min<int>(value, upper));
    const bool capped = value > live_max;
    const int limit_cost = actor >= 8 ? 11 : actor == 7 ? 33 : alternate ? 30 : 31;
    const int cost = (below ? 22 : 28) + (above ? 3 : 2) * limit_cost + 44 + (capped ? 20 : 0);

    const auto stack = cpu.r[29].w[0];
    const auto cap_return = vital == 0 ? (capped ? 0x1850b8u : 0x18509cu)
                                       : (capped ? 0x1850f8u : 0x1850dcu);
    // A completed original nested getter leaves these two stack slots.
    st64(stack - 16, static_cast<std::uint64_t>(static_cast<std::int64_t>(value)));
    st64(stack - 8, cap_return);
    st16(current, static_cast<std::uint16_t>(capped ? live_max : value));
    cpu.r[2].sd[0] = capped ? live_max : static_cast<std::uint16_t>(value);
    cpu.r[4].d[0] = actor;
    cpu.r[5].d[0] = 21 + vital;
    cpu.r[14].d[0] = detail::actors;
    cpu.r[15].d[0] = vital == 0 ? 1 : actor * detail::actor_stride;
    mmi::mult(cpu, 0, static_cast<std::uint32_t>(actor), detail::actor_stride);
    cpu.budget -= cost;
    detail::restore(cpu, 16, 21, 48, 64);
    return true;
}

// Item acquisition triggers game events in the original positive path.
// Consumption owns the quantity byte and the original saturation status.
// The nonpositive suffix has no calls or preemption checks, so it also completes
// with an exhausted budget and leaves the charged balance to its caller.
inline bool consume_inventory_delta(Cpu &cpu) {
    const auto item = cpu.r[17].d[0];
    const auto delta = cpu.r[19].sd[0];
    if (g_watch_on || delta > 0 || item >= detail::item_count ||
        !detail::stack_frame(cpu, 48) || !detail::code_at(0x31abe0, 0x1a60000eu))
        return false;

    const auto address = detail::inventory + static_cast<std::uint32_t>(item) * 3;
    const auto raw = static_cast<std::uint8_t>(ld8(address) + cpu.r[19].w[0]);
    const auto quantity = std::bit_cast<std::int8_t>(raw);
    const int cost = quantity < 0 ? 24 : quantity < 100 ? 29 : 32;

    st8(address, static_cast<std::uint8_t>(std::clamp<int>(quantity, 0, 99)));
    cpu.r[14].d[0] = address;
    cpu.r[15].d[0] = quantity < 0 ? item * 2 : quantity < 100 ? 1 : 99;
    cpu.r[2].sd[0] = quantity < 0 ? -1 : quantity < 100 ? 0 : 1;
    cpu.budget -= cost;
    detail::restore(cpu, 16, 19, 32, 48);
    return true;
}
}
