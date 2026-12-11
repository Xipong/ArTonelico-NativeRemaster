#pragma once
#include <string>
namespace host_window {
// SDL controls export observations/lifecycle hooks; their mutable UI state stays private.
bool window_overlay_visible();
bool menu_holding();
void wait_for_menu_close();
int key_card_state();
int configured_present_fps();
void sync_present_mode(int mode);
void release_window_cursor();
void set_speed_title(const std::string &title);
// Read pending SDL events and publish controller input for the next game tick.
void poll();
}
