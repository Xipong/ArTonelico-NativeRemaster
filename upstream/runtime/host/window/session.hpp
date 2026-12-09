#pragma once
#include "platform.hpp"
#include "../graphics_thread.hpp"
namespace ps2::tail_trace { class WindowPresentTrace; }
namespace quickmenu { struct Picture; }
namespace host_window {
// SDL owns the window. Only GraphicsThread invokes render-owner operations.
extern SDL_Window *g_window;
extern bool g_gpu_present;
extern host_presentation::GraphicsThread g_graphics;
void window_pixels(int &width, int &height);
void publish_window_mode();
void publish_overlay(const quickmenu::Picture *picture);
struct PresentationService {
    bool admitted{}, cap_limited{};
};
PresentationService service_gpu_presentation(ps2::tail_trace::WindowPresentTrace *trace = nullptr,
                                             bool allow_record = true,bool successor_queued = false);
void wait_for_render_event(std::uint32_t ticket, bool held_head, bool awaiting_gpu);
}
