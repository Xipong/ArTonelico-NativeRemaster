#pragma once
#include "at1_text_overlay.hpp"
#include <functional>
#include <memory>
#include <string_view>
#include <vector>

namespace ps2::at1_text {
using EventFileReader = std::function<std::shared_ptr<const std::vector<std::uint8_t>>(std::string_view, std::size_t)>;
// Read and validate immutable package, edits and matching EVDs in private.
// No process gate, font backend, guest allocation or live configuration is
// touched until the checked ELF has been installed by its owner.
struct StoryCandidate;
struct DiscardStory { void operator()(StoryCandidate *) const; };
using PreparedStory = std::unique_ptr<StoryCandidate, DiscardStory>;
PreparedStory prepare_story(const std::filesystem::path &package, const ColdTextElf &source_elf,
                            const EventFileReader &read_event, Mode mode, bool proportional,
                            std::string &error, const std::filesystem::path &edits = {});
bool install_story(PreparedStory story, const NativeFontConfig &font, std::string &error);
bool configure(const std::filesystem::path &package, const ColdTextElf &source_elf,
               const EventFileReader &read_event, Mode mode, const NativeFontConfig &font,
               std::string &error, const std::filesystem::path &edits = {});
inline bool configure(const std::filesystem::path &package, std::span<const std::uint8_t> elf,
               const EventFileReader &read_event, Mode mode, const NativeFontConfig &font,
               std::string &error, const std::filesystem::path &edits = {}) {
    return configure(package, ColdTextElf(elf), read_event, mode, font, error, edits);
}
}
