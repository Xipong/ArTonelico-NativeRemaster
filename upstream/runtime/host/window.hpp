#pragma once

#include <functional>
#include <iosfwd>

// Enumerated playback outputs only, before game startup. Empty device name = default.
int list_audio_outputs(std::ostream&);
bool open_window(bool fullscreen);
int run_window(const std::function<int()> &emulate,
               const std::function<int()> &finish_startup = {});
// Set up callbacks for the SDL window and virtual controller sessions.
void initialize_input();


namespace ps2::at1_native_music { struct ClockSnapshot; }
// EE-owner diagnostic only; not a device clock and never called by default.
ps2::at1_native_music::ClockSnapshot music_trace_pipe_clock() noexcept;
