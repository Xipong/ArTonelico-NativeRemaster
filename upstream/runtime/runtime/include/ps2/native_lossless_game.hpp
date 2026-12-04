#pragma once
#include <filesystem>
#include <iosfwd>
#include <memory>
#include <string_view>
namespace ps2::iop::native_music {
class LosslessMusicCatalog;
std::shared_ptr<const LosslessMusicCatalog> game_lossless_source();
// Call only while EE execution is stopped. Explicit opt-in manifest. Registers
// a source provider, not another player/device/SIF server. Failure disables it.
// Archive playback pins the selected catalog and validates it against the cue.
bool configure_game_lossless(std::string_view verified_boot_sha256,const std::filesystem::path &manifest);
void disable_game_lossless();
// Independent read-only catalog check, no game/device/provider state changes.
// 0: valid with candidate tracks; 2: invalid; 3: valid but no supported candidates.
// deep_pcm reads every selected source frame; returns 4 on decode failure.
// Neither mode proves playback/game identity; no provider state changes.
int inspect_game_lossless_pack(const std::filesystem::path&, std::ostream&, bool deep_pcm=false);
}

