#pragma once
#include <filesystem>
#include <string_view>
namespace ps2::iop::native_music {
// Call only while EE execution is stopped. Explicit opt-in manifest. Registers
// a source provider, not another player/device/SIF server. Failure disables it.
bool configure_game_lossless(std::string_view verified_boot_sha256,const std::filesystem::path &manifest);
void disable_game_lossless();
}
