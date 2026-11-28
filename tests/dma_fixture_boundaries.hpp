#pragma once
// These fixtures run the production DMA body without a new-game capture scope.
#include "at1_new_game_transition.hpp"
#include <cstdlib>

namespace ps2::gif { bool authored_path3_boundary() { return true; } }
namespace ps2::vif {
void transfer_capture_setup(const std::uint8_t *,const gs::at1_new_game_transition::ReadbackSlice &) { std::abort(); }
}
