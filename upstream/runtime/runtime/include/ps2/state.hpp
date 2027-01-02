#pragma once
#include "ps2/state_stream.hpp"

namespace ps2::state {
// This adapter owns the checkpoint layout and migration policy.
inline constexpr std::uint32_t current_version = 73;
}
