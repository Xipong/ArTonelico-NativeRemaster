#include "pacing.hpp"
#include "audio.hpp"
#include "audio_state.hpp"
#include "controls.hpp"
#include "../presentation.hpp"
#include "../simulation_wait.hpp"
#include "ps2/system.hpp"
#include "ps2/os.hpp"
#include "ps2/at1_hitch_history.hpp"
#include <SDL.h>
#include <cstdlib>
#include <thread>

namespace host_window {

host_simulation::Clock g_simulation_clock;
// PS2_NO_LIMIT=1 (docs/speed.md): a window run goes as fast as it can, with no wait for the sound device and no wait for the clock, to
// measure what the processor threads and the graphics chip can do. The sound plays out of step (it is dropped when it runs too far
// behind). Off unless set; "0" counts as off.
bool no_limit() {
    static const bool on = [] {
        const std::string value = ps2::os::env("PS2_NO_LIMIT");
        const bool set = !value.empty() && value != "0";
        if (set) std::fprintf(stderr, "[pace] PS2_NO_LIMIT is set: the game runs with no speed limit; the sound plays out of step\n");
        return set;
    }();
    return on;
}

// Keep the SDL performance-counter deadline; avoid the coarse Windows sleep
// quantum on the long part of the wait when a high-resolution timer is available.
void wait_until(std::uint64_t target, std::uint64_t frequency) {
#ifdef _WIN32
    if (host_simulation::try_wait_for_windows_deadline(target, frequency, SDL_GetPerformanceCounter)) return;
#endif
    host_simulation::wait_for_deadline_fallback(target, frequency, SDL_GetPerformanceCounter,
                                               SDL_Delay, std::this_thread::yield);
}


void TimedSourcePost::post(std::uint64_t target, std::uint64_t frequency) const {
    const auto natural = frequency ? host_simulation::observe_deadline(target, frequency,
        SDL_GetPerformanceCounter, Clock::now) : Clock::now();
    const auto nominal = std::chrono::ceil<Clock::duration>(std::chrono::seconds(1)) /
                         host_simulation::Clock::source_hz(ps2::g_options.pal);
    host_presentation::source_stamp = {source,natural,nominal};
    if (measure) begin = Clock::now();
    {
        const ps2::hitch_history::Scope post("source-post", "ee", source);
        ps2::post_present();
    }
    if (measure) end = Clock::now();
}
void pace(const TimedSourcePost &source) {
    if (no_limit()) {
        source.post();
        return;
    }
    const bool steer = g_simulation_clock.steer_audio(g_audio.id() != 0, g_pipe && g_pipe->full());
    const auto frequency = SDL_GetPerformanceFrequency();
    const auto started = steer ? audio_seconds() : 0.0;
    if (steer) g_pipe->frame(started);
    const auto period = steer
        ? host_simulation::Clock::steered_period(frequency, ps2::g_options.pal, g_pipe->queued_ms())
        : host_simulation::Clock::period(frequency, ps2::g_options.pal);
    const auto target = g_simulation_clock.deadline(SDL_GetPerformanceCounter(), period);
    source.post(target, frequency);
    {
        const ps2::hitch_history::Scope wait("clock-wait", "ee", source.source, target, frequency);
        wait_until(target, frequency);
    }
    if (!steer) return;

    const double hold = audio_seconds();
    {
        const ps2::hitch_history::Scope wait("audio-ceiling", "ee", source.source, 0, 0,
                                            std::chrono::milliseconds(1));
        while (g_audio.id() && g_pipe->queued_ms() > host_simulation::Clock::audio_ceiling_ms &&
               audio_seconds() - hold < host_simulation::Clock::audio_timeout_seconds) SDL_Delay(1);
    }
    const double finished = audio_seconds();
    g_pipe->note_wait(finished - started);
    note_audio(finished);
    if (g_simulation_clock.audio_wait_finished(finished - hold))
        std::fprintf(stderr, "[audio] the device did not drain its queue for a second; using the nominal game clock until it recovers\n");
}
void hold_for_menu() {
    if (!menu_holding()) return;
    const ps2::session_timing::Pause pause;
    const ps2::hitch_history::Scope hold("menu-hold", "ee", ps2::frames_run());
    const double since = audio_seconds();
    while (menu_holding()) std::this_thread::sleep_for(std::chrono::milliseconds(2));
    if (g_pipe) g_pipe->note_wait(audio_seconds() - since);  // the wait is no slowness of the game: no stretched sound after it
    g_simulation_clock.reset();
}

} // namespace host_window
