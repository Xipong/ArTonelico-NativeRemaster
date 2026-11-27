#pragma once

#include "ps2/cpu.hpp"
#include <cstdint>
#include <span>

namespace ps2::at1_battle_particle_ingress {

// Exact retail simulation writer/clear seams, before their original stores.
void spawn(const Cpu &) noexcept;
void advance(const Cpu &) noexcept;
void link_sorted(const Cpu &) noexcept;
void clear_pool(const Cpu &) noexcept;

// Collect the game author's typed primitives. The mixed legacy caller still
// owns ordering until every producer uses native scene submission.
void record_rotated(const Cpu &) noexcept;
using DeliverLegacy = void (*)(const std::uint8_t *, std::uint32_t);
[[nodiscard]] bool deliver_ordered(std::uint32_t dma_address,std::span<const std::uint8_t>,DeliverLegacy);
void retire_transfer(std::uint32_t dma_address,std::size_t bytes) noexcept;

} // namespace ps2::at1_battle_particle_ingress
