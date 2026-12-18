#pragma once
#include "at1_text_source.hpp"
#include <cstdint>
#include <span>
#include <string>
namespace ps2::at1_text {
// Bind localization to the loaded retail ELF and the held RPK component in
// the installed mount. With no package configured, do not touch either.
struct PreparedText {
    PreparedStory story;
    NativeFontConfig font;
    Mode mode{};
    std::filesystem::path ui_package;
    bool campaign_names{};
    std::string error;
};
PreparedText prepare_from_environment(const ColdTextElf &source_elf, const EventFileReader &events);
bool install_prepared(PreparedText text, const ColdTextElf &source_elf, std::string &error);
bool configure_from_environment(const ColdTextElf &source_elf, std::string &error);
bool configure_from_environment(std::span<const std::uint8_t> boot_elf, std::string &error);
bool requested();
}
