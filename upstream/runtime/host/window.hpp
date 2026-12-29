#pragma once

#include "window/player.hpp"
// Set up callbacks for the SDL window and virtual controller sessions.
void initialize_input();

namespace ps2::at1_native_music { struct ClockSnapshot; }
// EE-owner diagnostic only; not a device clock and never called by default.
ps2::at1_native_music::ClockSnapshot music_trace_pipe_clock() noexcept;
