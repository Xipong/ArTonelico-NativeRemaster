#pragma once
#include "ps2/disc.hpp"
#include "ps2/os.hpp"
#include <filesystem>
#include <stdexcept>
#include <vector>

namespace ps2::host {
inline constexpr char game_program[] = "cdrom0:\\SLPS_256.04;1";

inline bool open_game_data(const std::filesystem::path &directory) {
    return disc::open(os::utf8(directory / "disc.at1layout"));
}

inline std::vector<std::uint8_t> read_boot(const disc::NativeFile &program) {
    if (!program.read || !program.size || program.size > (64u << 20))
        throw std::runtime_error("cannot read bounded installed boot.elf");
    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(program.size));
    program.read(0, bytes.data(), bytes.size());
    return bytes;
}
}
