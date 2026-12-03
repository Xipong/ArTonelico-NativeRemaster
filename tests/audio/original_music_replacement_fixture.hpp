#pragma once

#include "native_music_replacement.hpp"
#include "ps2/native_lossless_game.hpp"

namespace original_music_fixture {
inline std::shared_ptr<ps2::iop::native_music::PcmSource> source;
inline std::optional<ps2::iop::native_music::GamePcmReplacement> adapter;

inline void disable() {
    ps2::at1_native_music::configure_replacement({}, nullptr);
    adapter.reset();
    source.reset();
    ps2::iop::native_music::disable_game_lossless();
}

inline bool configure(std::string_view boot, const std::filesystem::path &manifest) {
    disable();
    if (!ps2::iop::native_music::configure_game_lossless(boot, manifest)) return false;
    source = ps2::iop::native_music::game_lossless_source();
    adapter.emplace(*source);
    return ps2::at1_native_music::configure_replacement(boot,
        ps2::iop::native_music::GamePcmReplacement::callback, &*adapter);
}
}
