#include "session.hpp"
#include "window/audio.hpp"
#include "controls_internal.hpp"
#include "ps2/system.hpp"
#include "ps2/hitch.hpp"
#include <algorithm>
#include <cstdio>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace host_window {

std::string g_speed_title = "ps2-native-recomp";
std::string g_game_title;  // optional PS2_WINDOW_TITLE, supplied by the launcher
std::string g_notice_text;
std::string kStartNotice;  // the title for the first 30 s
Uint32 g_notice_until = 0;
// A short, nonmodal result for quick save/load, including in fullscreen.
std::string g_note_text;  // not empty while the note is up
Uint32 g_note_until = 0;
quickmenu::Picture g_note_picture;

void refresh_title() {
    std::string title = g_speed_title;
    if (!g_notice_text.empty()) title = g_notice_text + "   |   " + title;
    if (!g_game_title.empty()) title = g_game_title + "   |   " + title;
    SDL_SetWindowTitle(g_window, title.c_str());
}

// Linux/BSD message boxes can disappear behind the compositor. Keep SDL's
// window loop responsive there; Windows and macOS require the window owner.
#if !defined(_WIN32) && !defined(__APPLE__)
#define PS2_KEY_CARD_ON_A_THREAD 1
#endif

// SDL button IDs are nonnegative. One atomic publishes the dialog state
// or its answer. The detached worker owns its text, including during exit.
enum KeyCardChoice { kCardIdle=-3, kCardOpen=-2, kCardFailed=-1, kCardClose=0, kCardSave, kCardLoad, kCardEdit };
std::atomic<int> g_card{kCardIdle};
Uint32 g_focus_gained_ticks = 0;

void clear_start_notice() {
    if (g_notice_text != kStartNotice) return;
    g_notice_text.clear();
    refresh_title();
}

int key_card_dialog(SDL_Window *parent, const std::string &text) {
    const SDL_MessageBoxButtonData buttons[] = {
        {SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT | SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT, kCardClose, "Close"},
        {0, kCardSave, "Quick save (F5)"},
        {0, kCardLoad, "Quick load (F8)"},
#ifdef _WIN32
        {0, kCardEdit, "Edit keys.ini"},
#endif
    };
    SDL_MessageBoxData box{};
    box.flags = SDL_MESSAGEBOX_INFORMATION;
    box.window = parent;
    box.title = "Keys";
    box.message = text.c_str();
    box.numbuttons = static_cast<int>(std::size(buttons));
    box.buttons = buttons;
    int chosen = kCardClose;
    if (SDL_ShowMessageBox(&box, &chosen) == 0) return chosen < 0 ? kCardClose : chosen;
    std::fprintf(stderr, "[keys] cannot show the key card: %s\n", SDL_GetError());
    return kCardFailed;
}

void key_card_answer(int chosen) {
    refresh_cursor();
    if (chosen == kCardSave || chosen == kCardLoad)
        request_quick(chosen == kCardSave ? ps2::QuickKey::save : ps2::QuickKey::load);
#ifdef _WIN32
    else if (chosen == kCardEdit) edit_keys_file();
#endif
}

void take_key_card_answer() {
#ifdef PS2_KEY_CARD_ON_A_THREAD
    const int chosen = g_card.load(std::memory_order_acquire);
    if (chosen == kCardIdle || chosen == kCardOpen) return;
    g_card.store(kCardIdle, std::memory_order_release);
    key_card_answer(chosen);
#endif
}

void show_key_card(const char *why) {
#ifdef PS2_KEY_CARD_ON_A_THREAD
    if (g_card.load(std::memory_order_acquire) != kCardIdle) return;
#endif
    reload_keys_if_changed();
    auto text = keymap::card_text(g_keys);
    if (!g_keys_path.empty())
        text += "\nTo change keys: PC Settings > Controls, or edit this file (the game reads it again when you come back):\n" + g_keys_path + "\n";
    clear_start_notice();
    const Uint32 since_focus = SDL_GetTicks() - g_focus_gained_ticks;
    std::fprintf(stderr, "[keys] the key card opens (%s; the window got the keyboard focus %s)\n", why,
                 g_focus_gained_ticks && since_focus < 3000 ? (std::to_string(since_focus) + " ms before").c_str() : "more than 3 s before or never");
    SDL_ShowCursor(SDL_ENABLE);
#ifdef PS2_KEY_CARD_ON_A_THREAD
    g_card.store(kCardOpen, std::memory_order_release);
    std::thread([text=std::move(text), opened=ps2::hitch::Clock::now()] {
        const int chosen = key_card_dialog(nullptr, text);
        if (chosen != kCardFailed)
            std::fprintf(stderr, "[keys] the key card was closed after %.1f s (the game ran on behind it)\n", ps2::hitch::ms_since(opened) / 1000.0);
        g_card.store(chosen, std::memory_order_release);
    }).detach();
#else
    key_card_answer(key_card_dialog(g_window, text));
#endif
}

void request_quick(ps2::QuickKey key) {
    // A load may restore guest page bytes but cannot replay an old host request.
    if (key == ps2::QuickKey::load && !reset_system_settings()) return;
    ps2::quick_request(key);
}

void paint_notice() {
    if (g_note_text.empty()) {
        publish_overlay(nullptr);
        return;
    }
    int w = 0, h = 0;
    window_pixels(w, h);
    quickmenu::draw_note(w, h, g_note_text, g_note_picture);
    publish_overlay(&g_note_picture);
}

// On an ordinary close, retain the live machine and dirty card on failure.
bool admit_card_shutdown() {
    if (ps2::flush_memory_card()) return true;
    const auto message=quickmenu::player_text(
        "Memory card could not be saved. The game is still running. Free disk space or restore write access, then try closing again.",
        "Не удалось записать карту памяти. Игра продолжает работать. Освободите место или восстановите доступ к файлу, затем повторите выход.");
    SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Ar Tonelico", message.data(), g_window);
    return false;
}

bool handle_hotkey(SDL_Scancode key) {
    switch (key) {
    case SDL_SCANCODE_F2:
        cycle_look();
        return true;
    case SDL_SCANCODE_F5: request_quick(ps2::QuickKey::save); return true;
    case SDL_SCANCODE_F8: request_quick(ps2::QuickKey::load); return true;
    case SDL_SCANCODE_F9: request_quick(ps2::QuickKey::report); return true;
    case SDL_SCANCODE_F11:
        toggle_fullscreen();
        return true;
    default: return false;
    }
}

bool is_help_key(SDL_Scancode k) {
    const std::vector<int> &keys = g_keys.inputs[keymap::Help];
    return std::find(keys.begin(), keys.end(), static_cast<int>(k)) != keys.end();
}

void show_notice() {
    static bool card_error_reported=false;
    const bool card_error=ps2::memory_card_write_failed();
    if (card_error && !card_error_reported) {
        const auto message=quickmenu::player_text(
            "Memory card write failed. Your latest progress is still in memory; restore write access or free disk space.",
            "Ошибка записи карты памяти. Последний прогресс пока в памяти; восстановите доступ или освободите место.");
        SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Ar Tonelico", message.data(), g_window);
    }
    card_error_reported=card_error;
    ps2::QuickNotice n;
    if (ps2::quick_notice(n)) {
        g_notice_text = quickmenu::player_text(n.text, n.localized_text);
        g_notice_until = SDL_GetTicks() + (n.kind == 0 ? 5000u : 6000u);
        // Fullscreen has no title bar, so also show a short nonmodal notice.
        if (n.show_on_picture()) {
            g_note_text = g_notice_text;
            g_note_until = SDL_GetTicks() + 2500;
            paint_notice();
        }
        request_audio_notice(n.kind);
        refresh_title();
    } else if (!g_notice_text.empty() && static_cast<Sint32>(SDL_GetTicks() - g_notice_until) >= 0) {
        g_notice_text.clear();
        refresh_title();
    }
    if (!g_note_text.empty() && static_cast<Sint32>(SDL_GetTicks() - g_note_until) >= 0) {
        g_note_text.clear();
        paint_notice();
    }
}

bool key_card_open() { return g_card.load(std::memory_order_acquire) == kCardOpen; }

bool window_overlay_visible() { return !g_note_text.empty(); }
void set_speed_title(const std::string &title) { g_speed_title=title; refresh_title(); }

} // namespace host_window
