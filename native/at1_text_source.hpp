#pragma once
#include "at1_text_overlay.hpp"
#include <functional>
#include <string_view>
#include <vector>

namespace ps2::at1_text {
// Bounded source container; offset/size refer to RPK bytes, not ISO sectors.
// Reader returns true only when it filled the entire requested span.
struct SourceReader {
    std::uint64_t size{};
    std::function<bool(std::uint64_t, std::span<std::uint8_t>)> read;
    // Installed split RPK: the mount authenticates its name/extent table.
    // Zero means no such named entry; actual I/O failures throw.
    std::uint32_t (*named)(std::string_view, std::size_t, std::vector<std::uint8_t> *){};
};
// Optional editable text belongs to cold-start source configuration.
bool configure(const std::filesystem::path &package, const std::filesystem::path &elf,
               const std::filesystem::path &rpk, Mode mode, const NativeFontConfig &font,
               std::string &error, const std::filesystem::path &edits);
// Same binding/byte validation as the file API; no extraction or source writes.
bool configure(const std::filesystem::path &package, const ColdTextElf &source_elf,
               const SourceReader &rpk, Mode mode, const NativeFontConfig &font,
               std::string &error, const std::filesystem::path &edits = {});
inline bool configure(const std::filesystem::path &package, std::span<const std::uint8_t> elf,
               const SourceReader &rpk, Mode mode, const NativeFontConfig &font,
               std::string &error, const std::filesystem::path &edits = {}) {
    return configure(package, ColdTextElf(elf), rpk, mode, font, error, edits);
}
}
