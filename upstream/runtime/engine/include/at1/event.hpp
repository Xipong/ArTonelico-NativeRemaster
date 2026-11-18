#pragma once

#include <array>
#include <cstdint>
#include <span>
#include <vector>

namespace at1::event {

// All references are file offsets. The parser owns no machine or renderer state.
struct Dialogue {
    std::array<std::uint32_t, 5> metadata;
    std::uint32_t text;
};
struct Script {
    std::vector<Dialogue> dialogue;
    std::array<std::uint32_t, 2> streams{};
    std::vector<std::vector<std::uint32_t>> choices;
};

Script parse(std::span<const std::uint8_t> bytes);
} // namespace at1::event
