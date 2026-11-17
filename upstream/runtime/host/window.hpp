#pragma once

#include <functional>
#include <iosfwd>

// Enumerated playback outputs only, before game startup. Empty device name = default.
int list_audio_outputs(std::ostream&);
bool open_window(bool fullscreen);
int run_window(const std::function<int()> &emulate);
// reads SDL's events, the keyboard and the game controllers into the console's two controller ports (once a frame in a window
// run); host/pad_test.cpp calls it without a window
void poll_input();


namespace ps2::at1_native_music { struct ClockSnapshot; }
// EE-owner diagnostic only; not a device clock and never called by default.
ps2::at1_native_music::ClockSnapshot music_trace_pipe_clock() noexcept;
