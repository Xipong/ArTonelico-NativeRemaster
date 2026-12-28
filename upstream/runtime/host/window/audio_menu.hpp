#pragma once
#include "../settings.hpp"
namespace host_window {
ps2::at1_system_menu::AudioOutputLabel audio_output_label(const std::string &exact);
bool select_audio_output(host_settings::Video &video, int step, std::string &note);
}
