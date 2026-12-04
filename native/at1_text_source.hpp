#pragma once
#include "at1_text_overlay.hpp"
#include <functional>
#include <memory>
#include <string_view>
#include <vector>

namespace ps2::at1_text {
using EventFileReader = std::function<std::shared_ptr<const std::vector<std::uint8_t>>(std::string_view, std::size_t)>;
bool configure(const std::filesystem::path &package, const ColdTextElf &source_elf,
               const EventFileReader &read_event, Mode mode, const NativeFontConfig &font,
               std::string &error, const std::filesystem::path &edits = {});
inline bool configure(const std::filesystem::path &package, std::span<const std::uint8_t> elf,
               const EventFileReader &read_event, Mode mode, const NativeFontConfig &font,
               std::string &error, const std::filesystem::path &edits = {}) {
    return configure(package, ColdTextElf(elf), read_event, mode, font, error, edits);
}
}
