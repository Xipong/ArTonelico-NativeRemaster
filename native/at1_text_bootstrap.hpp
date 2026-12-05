#pragma once
#include <cstdint>
#include <span>
#include <string>
namespace ps2::at1_text {
// Bind localization to the loaded retail ELF and the held RPK component in
// the installed mount. With no package configured, do not touch either.
class ColdTextElf;
bool configure_from_environment(const ColdTextElf &source_elf, std::string &error);
bool configure_from_environment(std::span<const std::uint8_t> boot_elf, std::string &error);
bool requested();
}
