#pragma once
#include "../audio_output_device.hpp"
#include "../stretch.hpp"
namespace host_window {
// The SDL owner changes device identity; EE produces PCM and the callback consumes it.
extern ps2sound::OutputDeviceRecovery g_audio;
extern ps2sound::SoundPipe *g_pipe;
}
