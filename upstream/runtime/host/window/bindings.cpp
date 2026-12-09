#include "session.hpp"
#include "controls_internal.hpp"
#include "ps2/system.hpp"
#include "ps2/os.hpp"
#include "ps2/video.hpp"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>
#include "../keyboard_policy.hpp"
#ifdef _WIN32
#include <windows.h>
#include <shellapi.h>
#endif

namespace host_window {

keymap::Config g_keys = keymap::defaults();
std::string g_keys_path;
keymap_file::Snapshot g_keys_disk;
bool g_keys_disk_known=false,g_keys_reload_needed=false;
std::string g_keys_save_error;
std::filesystem::file_time_type g_keys_time{};
// The picture look (F2): how the picture is enlarged and smoothed for the window (display only, the game and the saved pictures do not
// change). The choice sits in keys.ini ('look = ...'); PS2_LOOK=0..5 or a look word overrides it for a run and is not written.
int g_look = keymap::kDefaultLook;
bool g_look_forced = false;

void refresh_cursor() {
    if(g_window)g_cursor.update(g_window);
}

void remember_keys_time() {
    std::error_code error;
    const auto t = std::filesystem::last_write_time(ps2::os::path(g_keys_path), error);
    if (!error) g_keys_time = t;
}

void publish_key_bindings() {
    at1_host_input::publish(g_keys);
    const bool showing_bindings = g_notice_text == kStartNotice;
    kStartNotice = "Map [" + keymap::keys_text(g_keys, keymap::R2) + "]  Jump / Back ["
        + keymap::keys_text(g_keys, keymap::Cross) + "]  Confirm [" + keymap::keys_text(g_keys, keymap::Circle)
        + "]  Game menu [" + keymap::keys_text(g_keys, keymap::Triangle) + "]  PC menu [F1]";
    if (showing_bindings) g_notice_text = kStartNotice;
}

// Reads keys.ini completely; atomically creates defaults only when absent.
// I/O failure preserves current bindings. Invalid parsed lines are still logged.
void load_keys() {
    std::string text;
    bool have = false;
    try {
        const auto path=std::filesystem::absolute(std::filesystem::path(std::u8string(g_keys_path.begin(),g_keys_path.end())));
        auto snapshot=keymap_file::read(path);
        have=snapshot.exists;
        if(have)text=snapshot.bytes;
        else {
            const auto defaults=keymap::default_file_text();
            keymap_file::commit(path,snapshot,defaults);
            snapshot={true,defaults};
            std::fprintf(stderr,"[keys] created %s with the default keys\n",g_keys_path.c_str());
        }
        g_keys_disk=std::move(snapshot);g_keys_disk_known=true;g_keys_reload_needed=false;
    } catch(const std::exception &error) {
        // In particular, focus return must not replace working bindings after
        // a partial/failed read or overwrite an unreadable file with defaults.
        publish_key_bindings();
        g_key_note="Keys reload failed; current bindings kept.";
        std::fprintf(stderr,"[keys] cannot load/create %s: %s; current bindings kept\n",g_keys_path.c_str(),error.what());
        return;
    }
    if(g_key_note=="Keys reload failed; current bindings kept.")g_key_note.clear();
    keymap::Config config = keymap::defaults();
    std::vector<std::string> problems;
    if (have) keymap::parse(text, config, problems);
    for (const std::string &p : problems) std::fprintf(stderr, "[keys] %s, %s\n", g_keys_path.c_str(), p.c_str());
    g_keys = config;
    publish_key_bindings();
    if (!g_look_forced && config.look >= 0) g_look = config.look;
    g_keys.look = g_look;
    ps2::set_video_options(static_cast<std::uint32_t>(g_look));
    remember_keys_time();
    std::fprintf(stderr, "[keys] %s: %s%zu problem%s\n", g_keys_path.c_str(), have ? "read, " : "defaults, ", problems.size(),
                 problems.size() == 1 ? "" : "s");
    refresh_cursor();
}

// when the window gets the focus back, and when the key card opens: pick up changes the player made to keys.ini
void reload_keys_if_changed() {
    if (g_keys_path.empty()) return;
    std::error_code error;
    const auto t = std::filesystem::last_write_time(ps2::os::path(g_keys_path), error);
    if (error || t != g_keys_time || g_keys_reload_needed) load_keys();  // missing: written again with the defaults
}

#ifdef _WIN32
void edit_keys_file() {
    const std::wstring path = ps2::os::path(g_keys_path).wstring();
    if (reinterpret_cast<INT_PTR>(ShellExecuteW(nullptr, L"open", path.c_str(), nullptr, nullptr, SW_SHOWNORMAL)) <= 32)
        ShellExecuteW(nullptr, L"open", L"notepad.exe", (L"\"" + path + L"\"").c_str(), nullptr, SW_SHOWNORMAL);
}
#endif
// keys.ini with some lines changed (`change` maps the file's text to the new text, e.g. with keymap::with_look), the other lines as they are
bool rewrite_keys_file(const std::function<std::string(const std::string &)> &change, const char *what) {
    g_keys_save_error.clear();
    if (g_keys_path.empty()){g_keys_save_error="No keys.ini path.";return false;}
    try {
        keymap_file::require(g_keys_disk_known,"reload keys.ini before saving");
        const auto path=std::filesystem::absolute(std::filesystem::path(std::u8string(g_keys_path.begin(),g_keys_path.end())));
        const auto bytes=change(g_keys_disk.exists?g_keys_disk.bytes:keymap::default_file_text());
        keymap_file::commit(path,g_keys_disk,bytes);
        g_keys_disk={true,bytes};
        remember_keys_time();
        return true;
    } catch(const std::exception &error) {
        g_keys_save_error=error.what();
        if(g_keys_save_error.find("changed externally")!=std::string::npos){
            g_keys_reload_needed=true;
            g_keys_save_error="keys.ini changed; reopen PC menu to reload";
        }
        std::fprintf(stderr,"[keys] cannot save %s (%s): %s; changes are session-only\n",
                     g_keys_path.c_str(),what,error.what());
        return false;
    }
}

// F2: the next look (step -1: the one before, from the quick menu). The title says which one, and the choice goes into keys.ini (the
// other lines of the file stay as they are).
void cycle_look(int step) {

    g_look = (g_look + step + keymap::kLookCount) % keymap::kLookCount;
    g_keys.look = g_look;
    ps2::set_video_options(static_cast<std::uint32_t>(g_look));
    g_notice_text = std::string("Picture look (F2): ") + keymap::look_name(g_look);
    g_notice_until = SDL_GetTicks() + 4000;
    refresh_title();
    std::fprintf(stderr, "[video] picture look %d: %s\n", g_look, keymap::look_name(g_look));
    if (g_look_forced) return;
    rewrite_keys_file([](const std::string &t) { return keymap::with_look(t, g_look); }, "look");
}

// the lines of keys.ini for these buttons, written with the keys now in force (comments and every other line stay as they are)
bool write_key_lines(const std::vector<int> &actions) {
    if (actions.empty()) return true;
    publish_key_bindings();
    return rewrite_keys_file(
        [&](const std::string &text) {
            return at1_host_input::edited_file_text(text, g_keys, actions);
        },
        "new keys");
}

bool controller_input(const SDL_Event &event) {
    return event.type == SDL_CONTROLLERBUTTONDOWN || event.type == SDL_CONTROLLERBUTTONUP ||
           event.type == SDL_CONTROLLERAXISMOTION;
}

SDL_JoystickID controller_id(const SDL_Event &event) {
    return event.type == SDL_CONTROLLERAXISMOTION ? event.caxis.which : event.cbutton.which;
}

SDL_JoystickID controller_id(SDL_GameController *pad) {
    return pad ? SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(pad)) : -1;
}

int binding_input(const SDL_Event &event) {
    switch (event.type) {
    case SDL_KEYDOWN: return event.key.repeat ? 0 : event.key.keysym.scancode;
    case SDL_MOUSEBUTTONDOWN: return desktop_input::mouse_input(event.button.button);
    case SDL_MOUSEWHEEL:
        if (const int vertical = desktop_input::wheel_vertical(event.wheel))
            return vertical > 0 ? keymap::kWheelUp : keymap::kWheelDown;
        break;
    }
    return 0;
}

bool binding_cancelled(const SDL_Event &event) {
    return event.type == SDL_CONTROLLERBUTTONDOWN ||
        (event.type == SDL_KEYDOWN && event.key.keysym.scancode == SDL_SCANCODE_ESCAPE);
}

} // namespace host_window
