#pragma once
#include "iop/spu2.hpp"
#include "ps2/state_stream.hpp"
#include <stdexcept>

namespace ps2::iop::spu2 {

// The cinematic player saves only the first bus. The other bus receives
// the stage defaults when the movie returns control to the game.
struct CinematicReverb {
    bool saved{};
    ReverbSettings settings{};
};
inline CinematicReverb g_cinematic_reverb;

inline void reset_cinematic_audio() { g_cinematic_reverb = {}; }

inline void cinematic_audio_state(ps2::state::Stream &s) {
    auto &[saved, settings] = g_cinematic_reverb;
    s.fields(saved, settings.studio_large, settings.depth);
}

inline void configure_game_mixer(bool clear_work) {
    configure_mixer(0, 8, 0x3fff, clear_work);
    configure_mixer(1, 0, 0x3fff, clear_work);
    select_analog_output();
}

inline void clear_game_reverb_work() {
    clear_reverb_work(0);
    clear_reverb_work(1);
}

inline void begin_cinematic_audio() {
    g_cinematic_reverb = {true, reverb_settings(0)};
    for (unsigned index = 0; index < 2; ++index) {
        set_reverb_enabled(index, false);
        set_sequence_reverb_depth(index, 0);
    }
}

inline void end_cinematic_audio(bool clear_work) {
    if (!g_cinematic_reverb.saved) throw std::runtime_error("Missing movie reverb settings");
    configure_game_mixer(clear_work);
    apply_reverb_settings(0, g_cinematic_reverb.settings);
    g_cinematic_reverb = {};
}
} // namespace ps2::iop::spu2
