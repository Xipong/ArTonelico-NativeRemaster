#pragma once
#include <cstdint>
#include <span>
#include <string>
namespace ps2::at1_text {
// Called on the EE owner after ELF load and before the first cold boot.
// With no package variable this is inert. ISO boot must pass its actual ELF bytes
// and retain the already-open runtime disc until synchronous configuration ends.
// ISO reads RPK.BIN from that disc; PS2_AT1_TEXT_SOURCE is only for direct ELF boot.
bool configure_from_environment(const std::string &program, bool from_disc,
                                std::span<const std::uint8_t> boot_elf, std::string &error);
bool requested();
}
