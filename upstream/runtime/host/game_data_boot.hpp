#pragma once
#include "ps2/disc.hpp"
#include "ps2/os.hpp"
#include <filesystem>

namespace ps2::host {
inline constexpr char game_program[] = "cdrom0:\\SLPS_256.04;1";

inline bool open_game_data(const std::filesystem::path &directory) {
    return disc::open_installation(os::utf8(directory));
}

}
