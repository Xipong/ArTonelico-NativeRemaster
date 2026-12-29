#pragma once
// Private SDL-owner state shared by input, bindings, hotkeys and settings.
#include "window/control_state.hpp"
#include "window/session.hpp"
#include "../at1_host_input.hpp"
#include "controller_button_state.hpp"
#include "../input_dispatcher.hpp"
#include "../at1_cursor.hpp"
#include "../keymap_file.hpp"
#include "../quickmenu.hpp"
#include "../settings.hpp"
#include "at1_system_menu.hpp"
#include <atomic>
#include <filesystem>
#include <vector>
namespace host_window {
enum Button : std::uint16_t {
    kSelect = 1u << 0, kL3 = 1u << 1, kR3 = 1u << 2, kStart = 1u << 3,
    kUp = 1u << 4, kRight = 1u << 5, kDown = 1u << 6, kLeft = 1u << 7,
    kL2 = 1u << 8, kR2 = 1u << 9, kL1 = 1u << 10, kR1 = 1u << 11,
    kTriangle = 1u << 12, kCircle = 1u << 13, kCross = 1u << 14, kSquare = 1u << 15,
};


extern at1_host_input::Activity g_input_activity;
extern at1_host_input::InputDispatcher g_input_dispatcher;
extern at1_host_input::PortGate g_port_gate[2], g_connection_gate[2];
extern host_input::ControllerButtons g_pad_buttons[2];
extern std::uint16_t g_pad_triggers[2];
extern at1_host_input::Cursor g_cursor;
extern host_settings::Session g_settings;
extern host_settings::Video g_live_video;
extern bool g_controls_wait_release;
extern unsigned g_controls_page;
extern int g_controls_capture;
extern at1::settings::StatusMessage g_controls_note;
using ps2::at1_system_menu::Section;
extern Section g_settings_section;
extern bool g_system_settings;
void drain_native_actions();
bool scripted_pads();
bool write_key_lines(const std::vector<int> &actions);

bool controller_input(const SDL_Event &event);
SDL_JoystickID controller_id(const SDL_Event &event);
SDL_JoystickID controller_id(SDL_GameController *pad);
int binding_input(const SDL_Event &event);
bool binding_cancelled(const SDL_Event &event);
bool set_player_video(const host_settings::Video &target, std::string &error);
void load_pc_settings_text(const std::filesystem::path &path);
bool russian_text_active();
bool reset_system_settings();
void service_system_settings();
ps2::at1_system_menu::HostView system_settings_view();
bool system_controls_event(const SDL_Event &event);
}
