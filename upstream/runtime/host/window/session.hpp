#pragma once
#include "window/sdl_session.hpp"
namespace quickmenu { struct Picture; }
namespace host_window {
bool window_overlay_visible();
int configured_present_fps();
void sync_present_mode(int mode);
void release_window_cursor();
extern bool g_gpu_present;
void publish_window_mode();
void publish_overlay(const quickmenu::Picture *picture);
void wait_for_render_event(std::uint32_t ticket, bool held_head, bool awaiting_gpu);
}
