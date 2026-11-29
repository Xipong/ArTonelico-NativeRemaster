#pragma once
// These fixtures run production DMA without deferred draw leases or a new-game capture scope.
#include "at1_deferred_enter.hpp"
#include "at1_new_game_transition.hpp"
#include "at1_scene_fade.hpp"
#include <cstdlib>

namespace ps2::gif {
bool authored_path3_boundary() { return true; }
bool sparse_hse_ready() { return false; }
bool transfer_deferred(std::span<const std::uint8_t>,const at1::deferred_enter::DrawEvent &,
                       std::span<const std::uint8_t>) { std::abort(); }
void transfer_sparse_hse(const at1::native_packets::Message &) { std::abort(); }
void transfer_fade(const std::uint8_t *,std::uint32_t,gs::scene_fade::Receipt) { std::abort(); }
}
namespace ps2::vif {
void transfer_capture_setup(const std::uint8_t *,const gs::at1_new_game_transition::ReadbackSlice &) { std::abort(); }
}
