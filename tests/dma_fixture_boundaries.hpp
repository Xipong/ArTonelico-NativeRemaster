#pragma once
// These fixtures run the production DMA body without either an authored
// battle-particle producer or a new-game transition capture scope.
#include "at1_battle_particle_ingress.hpp"
#include "at1_new_game_transition.hpp"
#include <cstdlib>

namespace ps2::gif { bool authored_path3_boundary() { return true; } }
namespace ps2::vif {
void transfer_capture_setup(const std::uint8_t *,const gs::at1_new_game_transition::ReadbackSlice &) { std::abort(); }
}
namespace ps2::at1_battle_particle_ingress {
bool deliver_ordered(std::uint32_t,std::span<const std::uint8_t>,DeliverLegacy) { return false; }
void retire_transfer(std::uint32_t,std::size_t) noexcept {}
}