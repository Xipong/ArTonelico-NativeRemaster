#pragma once

#include "at1_scene_registry.hpp"
#include "ps2/fpu.hpp"
#include <array>
#include <bit>
#include <cstdint>

namespace ps2::at1_field_interaction {

using Position = std::array<std::uint32_t, 3>;

inline Position position(std::uint32_t actor) {
    return {ld32(actor + 96), ld32(actor + 100), ld32(actor + 104)};
}

inline Position displacement(const Position &target, const Position &origin) {
    return {fp::sub(target[0], origin[0]), fp::sub(target[1], origin[1]), fp::sub(target[2], origin[2])};
}

inline std::uint32_t square_length(const Position &delta) {
    return fp::add(fp::add(fp::mul(delta[0], delta[0]), fp::mul(delta[1], delta[1])),
                   fp::mul(delta[2], delta[2]));
}

struct Quadrant {
    std::uint32_t first_ratio, second_ratio;
    std::array<unsigned, 3> sectors;
};

inline constexpr std::array quadrants{
    Quadrant{0x3ed413ca, 0x401a8275, {2, 3, 4}},
    Quadrant{0x3ed413cb, 0x401a8278, {2, 1, 8}},
    Quadrant{0x3ed413e7, 0x401a8289, {6, 5, 4}},
    Quadrant{0x3ed413dd, 0x401a8286, {6, 7, 8}},
};

// The action consumes a sector, so the authored angular cutoffs can be
// compared directly against an axis ratio. Each boundary is the first
// quotient assigned to the next sector by the original atan2 arithmetic.
inline unsigned direction(std::uint32_t dx, std::uint32_t dz) {
    const unsigned quadrant = (dx >> 31) + 2 * (dz >> 31);
    auto const &cut = quadrants[quadrant];
    if (!fp::exponent(dx)) return cut.sectors[0];
    if (!fp::exponent(dz)) return cut.sectors[2];
    std::uint32_t flags = 0;
    const auto ratio = fp::ee::div(flags, dx & fp::kAbs, dz & fp::kAbs);
    return cut.sectors[unsigned(ratio >= cut.first_ratio) + unsigned(ratio >= cut.second_ratio)];
}

inline bool faces(unsigned player_direction, unsigned target_direction) {
    const unsigned clockwise = target_direction == 8 ? 1 : target_direction + 1;
    const unsigned counterclockwise = target_direction == 1 ? 8 : target_direction - 1;
    return player_direction == target_direction || player_direction == clockwise ||
           player_direction == counterclockwise;
}

// The source distance is truncated to binary32 before comparison. Comparing
// against the square of the next larger value admits the same radius edge.
// Each selected distance then becomes a strict bound, with equal distances
// preserving the earlier slot.
inline constexpr double radius_end = std::bit_cast<float>(std::uint32_t{0x42adc751});
inline std::uint32_t select(std::uint32_t player) {
    constexpr std::uint32_t companion_a = 0xd0af00, companion_b = 0xd0b0d0;
    auto const &actors = at1_scene_registry::actors;
    const auto origin = position(player);
    const auto facing = (ld32(player + 416) >> 4) & 15u;
    double limit = radius_end * radius_end;
    std::uint32_t winner = 0;
    for (auto slot = actors.next(1); slot < at1_scene_registry::slot_count; slot = actors.next(slot + 1)) {
        const auto candidate = at1_scene_registry::actor_at(slot);
        if (candidate == companion_a || candidate == companion_b) continue;
        const auto delta = displacement(position(candidate), origin);
        const auto squared = square_length(delta);
        if (fp::to_double(squared) >= limit || !faces(facing, direction(delta[0], delta[2]))) continue;
        const auto rounded = fp::to_double(fp::sqrt(squared));
        limit = rounded * rounded;
        winner = candidate;
    }
    return winner;
}

inline void begin_action(std::uint32_t actor, std::uint8_t mode) {
    st8(actor + 225, mode);
    st8(actor + 236, 0);
    st16(actor + 238, 0);
    st64(actor + 416, ld64(actor + 416) & ~std::uint64_t{14});
}

inline bool interact(std::uint32_t player) {
    const auto target = select(player);
    if (!target) return false;
    begin_action(target, 5);
    begin_action(player, 6);
    st16(player + 246, ld16(player + 188));
    st32(player + 256, (ld32(player + 212) >> 1) & 1u);
    st8(player + 236, 4);
    return true;
}

// The original caller still owns input cadence and action completion. Keep
// the bounded field-query accounting at that boundary, without intermediate
// time slices spent traversing the default dialogue lookup.
inline void confirm(Cpu &c) {
    const bool started = interact(c.r[4].w[0]);
    constexpr int selector_cycles = 26;
    constexpr int source_slot_cycles = 52;
    constexpr int action_cycles = 56;
    c.budget -= selector_cycles + source_slot_cycles * (at1_scene_registry::slot_count - 1) +
                (started ? action_cycles : 0);
    set32(c.r[2], started);
    c.pc = c.r[31].w[0];
}

} // namespace ps2::at1_field_interaction
