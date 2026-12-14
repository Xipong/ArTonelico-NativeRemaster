#pragma once

#include <cstdint>

namespace ps2 {

// Guest timing shared by the system and generated camera, pose and cadence code.
inline constexpr std::uint64_t kEeClock = 294912000ull;
std::uint64_t now();
std::uint64_t hblank_cycles();

}
