#pragma once
#include <filesystem>
#include <iosfwd>
#include <string_view>
namespace ps2::iop::native_music {
// Call only while EE execution is stopped. Explicit opt-in manifest. Registers
// a source provider, not another player/device/SIF server. Failure disables it.
// V3 manifests opt in to source-bound loops. The explicit override also allows
// loops for older manifests; the exact live source admission is unchanged.
bool configure_game_lossless(std::string_view verified_boot_sha256,const std::filesystem::path &manifest, bool enable_source_bound_loops=false);
void disable_game_lossless();
// Independent read-only catalog check, no game/device/provider state changes.
// 0: valid with candidate tracks; 2: invalid; 3: valid but no supported candidates.
// deep_pcm reads every selected source frame; returns 4 on decode failure.
// Neither mode proves playback/game identity; no provider state changes.
int inspect_game_lossless_pack(const std::filesystem::path&, std::ostream&, bool deep_pcm=false);
}

