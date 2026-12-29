#include "audio_menu.hpp"
#include "audio_output_label.hpp"
#include "window/audio_state.hpp"
#include "../window.hpp"
#include "at1_audio_trace.hpp"
#include <cmath>

namespace host_window {
ps2::at1_system_menu::AudioOutputLabel audio_output_label(const std::string& exact) {
    return ps2sound::output_choice_label(audio_choices(false).choices(),exact);
}

// Keep missing selected names until the user explicitly moves to another choice.
bool select_audio_output(host_settings::Video& video,int step,std::string& note) {
    const auto& inventory=audio_choices(true);
    const auto& choices=inventory.choices();
    auto found=std::find(choices.begin(),choices.end(),video.audio_device);
    std::size_t index=0;
    if(found!=choices.end()) {
        index=std::size_t(found-choices.begin());
        if(step<0)index=index?index-1:choices.size()-1;
        else index=(index+1)%choices.size();
    }
    video.audio_device=choices[index];video.audio_device_known=true;
    note=inventory.listed()?"":"Names unavailable: default only";
    return true;
}

} // namespace host_window

using host_window::g_pipe;

ps2::at1_native_music::ClockSnapshot music_trace_pipe_clock() noexcept {
    ps2::at1_native_music::ClockSnapshot result{};
    if (!g_pipe) return result;
    const auto pipe = g_pipe->stats();
    // Keep JSON integer-only, finite and bounded. The diagnostic position can
    // jump on flush/WSOLA; it must not be treated as a cue's consumed samples.
    if (!std::isfinite(pipe.consumed) || pipe.consumed < 0.0 ||
        pipe.consumed >= 18446744073709551616.0) return result;
    result.pipe_valid = true;
    result.accepted_frames = pipe.pushed;
    result.dropped_frames = pipe.dropped;
    result.played_frames = pipe.played;
    result.silence_frames = pipe.silence;
    result.dry_events = pipe.dry;
    result.source_position_frames = static_cast<std::uint64_t>(pipe.consumed);
    return result;
}
