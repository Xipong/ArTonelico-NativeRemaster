#pragma once
#include "window/platform.hpp"
#include "../settings.hpp"
namespace host_window {
void initialize_audio(int buffer_frames, bool muted);
void configure_audio_notices();
void request_audio_notice(int kind);
void recover_audio_device();
void audio_device_event(const SDL_AudioDeviceEvent &event);
void log_window_audio_event(const SDL_WindowEvent &event);
void finish_audio();
void note_audio(double now);
double audio_seconds();
double queued_ms();
ps2::at1_system_menu::AudioOutputLabel audio_output_label(const std::string &exact);
bool select_audio_output(host_settings::Video &video, int step, std::string &note);
}
