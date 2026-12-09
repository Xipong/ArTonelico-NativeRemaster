#include "session.hpp"
#include "audio.hpp"
#include "controls_internal.hpp"
#include "ps2/system.hpp"
#include "ps2/os.hpp"
#include "ps2/hitch.hpp"
#include "ps2/video.hpp"
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <thread>
#include <vector>
#include "../keyboard_policy.hpp"

namespace host_window {

std::string g_speed_title = "ps2-native-recomp";
std::string g_game_title;  // optional PS2_WINDOW_TITLE, supplied by the launcher
std::string g_notice_text;
std::string kStartNotice = "F1 = PC menu";  // the title for the first 30 s
Uint32 g_notice_until = 0;
quickmenu::Menu g_menu;
std::atomic<bool> g_menu_hold{false};
std::string g_key_note;  // the keys page's message line: what the last change did
quickmenu::Picture g_menu_picture;
Uint32 g_menu_opened_ticks = 0;
int g_stick_step = 0;  // primary controller's menu stick hysteresis

// The filter of upscaled 2D art (PS2_SHARP_2D: 0 soft, 1 sharp, 2 sharpest), the same way: this run's and keys.ini's for the next start.
int g_sharp_now = 1, g_sharp_next = 1;
bool g_sharp_locked = false;
// A short, nonmodal result for quick save/load, including in fullscreen.
std::string g_note_text;  // not empty while the note is up
Uint32 g_note_until = 0;
bool g_overlay_on = false;  // g_menu_picture is laid over the game's picture (the menu, or the note)
void refresh_title() {
    std::string title = g_speed_title;
    if (!g_notice_text.empty()) title = g_notice_text + "   |   " + title;
    if (!g_game_title.empty()) title = g_game_title + "   |   " + title;
    SDL_SetWindowTitle(g_window, title.c_str());
}

// F1 (or the help key, H by default): the key card. A message box of the system. The buttons are the quick save and the quick load,
// for laptops where F5 and F8 need the Fn key.
//
// Windows and macOS: the box blocks the window thread while it is open (Windows keeps answering the window's messages inside the box;
// the game holds: the picture stands, the sound goes quiet, and it goes on where it was when the box closes).
//
// Everywhere else (Linux, the BSDs): the box runs on a thread of its own and the game keeps running behind it. SDL's box there is a
// separate program (zenity) or a window of the compositor, and the window thread must never wait for it: a box that is hidden by the
// compositor, opened on another workspace, or simply not noticed stopped the whole game for as long as it stood (the window thread
// answers the compositor, draws the pictures and takes the emulation's frames; GTA III froze 14 s that way on 2026-10-29,
// docs/linux.md "The window freeze"). The answer is taken in poll(), on the window thread.
#if !defined(_WIN32) && !defined(__APPLE__)
#define PS2_KEY_CARD_ON_A_THREAD 1
#endif

enum KeyCardChoice { kCardClose, kCardSave, kCardLoad, kCardEdit };

struct KeyCard {
    std::string text;
    std::atomic<int> state{0};  // 0 no box, 1 the box is open (its thread is in SDL_ShowMessageBox), 2 closed, the answer waits in poll()
    std::atomic<int> chosen{kCardClose};
    std::atomic<bool> failed{false};
    ps2::hitch::Clock::time_point opened{};
};
// never destroyed: a box that is still open when the program ends must not meet a destroyed object
KeyCard &g_card = *new KeyCard;
Uint32 g_focus_gained_ticks = 0;  // when the window last got the keyboard focus, for the log line when the card opens

// what happens after the box: restore the cursor and handle the button that was chosen
void key_card_answer(int chosen) {
    refresh_cursor();
    if (chosen == kCardSave || chosen == kCardLoad)
        request_quick(chosen == kCardSave ? ps2::QuickKey::save : ps2::QuickKey::load, "a button of the key card");
#ifdef _WIN32
    else if (chosen == kCardEdit) edit_keys_file();
#endif
}

// the window thread, once per pass of poll(): the box on its thread has closed
void take_key_card_answer() {
#ifdef PS2_KEY_CARD_ON_A_THREAD
    if (g_card.state.load(std::memory_order_acquire) != 2) return;
    const double seconds = ps2::hitch::ms_since(g_card.opened) / 1000.0;
    if (!g_card.failed.load()) std::fprintf(stderr, "[keys] the key card was closed after %.1f s (the game ran on behind it)\n", seconds);
    const int chosen = g_card.chosen.load();
    g_card.state.store(0, std::memory_order_release);
    key_card_answer(chosen);
#endif
}

// why: the name of the key that opened it, for the log (how a card opens that nobody meant to open is the question this answers)
void show_key_card(const char *why) {
#ifdef PS2_KEY_CARD_ON_A_THREAD
    if (g_card.state.load(std::memory_order_acquire) != 0) return;  // one box at a time
#endif
    reload_keys_if_changed();
    g_card.text = keymap::card_text(g_keys);
    if (!g_keys_path.empty())
        g_card.text += "\nTo change keys: \"Change keys\" in the quick menu, or edit this file (the game reads it again when you come back):\n" + g_keys_path + "\n";
    if (g_notice_text == kStartNotice) {
        g_notice_text.clear();
        refresh_title();
    }
    const Uint32 since_focus = SDL_GetTicks() - g_focus_gained_ticks;
    std::fprintf(stderr, "[keys] the key card opens (%s; the window got the keyboard focus %s)\n", why,
                 g_focus_gained_ticks && since_focus < 3000 ? (std::to_string(since_focus) + " ms before").c_str() : "more than 3 s before or never");
    SDL_ShowCursor(SDL_ENABLE);
    g_card.opened = ps2::hitch::Clock::now();
#ifdef PS2_KEY_CARD_ON_A_THREAD
    g_card.failed.store(false);
    g_card.chosen.store(kCardClose);
    g_card.state.store(1, std::memory_order_release);
    std::thread([] {
        SDL_MessageBoxButtonData buttons[] = {
            {SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT | SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT, kCardClose, "Close"},
            {0, kCardSave, "Quick save (F5)"},
            {0, kCardLoad, "Quick load (F8)"},
        };
        SDL_MessageBoxData box{};
        box.flags = SDL_MESSAGEBOX_INFORMATION;
        box.window = nullptr;  // the box is not tied to the game window, whose thread is not the one that waits for it
        box.title = "Keys (F1)";
        box.message = g_card.text.c_str();
        box.numbuttons = static_cast<int>(std::size(buttons));
        box.buttons = buttons;
        int chosen = kCardClose;
        if (SDL_ShowMessageBox(&box, &chosen) != 0) {
            std::fprintf(stderr, "[keys] cannot show the key card: %s\n", SDL_GetError());
            g_card.failed.store(true);
            chosen = kCardClose;
        }
        g_card.chosen.store(chosen);
        g_card.state.store(2, std::memory_order_release);
    }).detach();
#else
    SDL_MessageBoxButtonData buttons[] = {
        {SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT | SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT, kCardClose, "Close"},
        {0, kCardSave, "Quick save (F5)"},
        {0, kCardLoad, "Quick load (F8)"},
#ifdef _WIN32
        {0, kCardEdit, "Edit keys.ini"},
#endif
    };
    SDL_MessageBoxData box{};
    box.flags = SDL_MESSAGEBOX_INFORMATION;
    box.window = g_window;
    box.title = "Keys (F1)";
    box.message = g_card.text.c_str();
    box.numbuttons = static_cast<int>(std::size(buttons));
    box.buttons = buttons;
    int chosen = kCardClose;
    if (SDL_ShowMessageBox(&box, &chosen) != 0) {
        std::fprintf(stderr, "[keys] cannot show the key card: %s\n", SDL_GetError());
        chosen = kCardClose;
    }
    key_card_answer(chosen);
#endif
}
void request_quick(ps2::QuickKey key, const char *why) {
    close_menu(why ? why : key == ps2::QuickKey::save ? "Quick save" : key == ps2::QuickKey::load ? "Quick load" : "F9");
    // A load may restore guest page bytes but cannot replay an old host request.
    if (key == ps2::QuickKey::load && !reset_system_settings()) return;
    ps2::quick_request(key);
}
// Makes the panel (the menu, or the note after it) for the window's size and hands it to the one who draws (or takes it away).
void menu_paint() {
    g_overlay_on = g_menu.is_open() || !g_note_text.empty();
    if (!g_overlay_on) {
        publish_overlay(nullptr);
        return;
    }
    int w = 0, h = 0;
    window_pixels(w, h);
    if (g_menu.is_open()) {
        quickmenu::Values v;
        v.confirm_key=keyboard_policy::label(g_keys,keyboard_policy::Command::confirm);
        v.cancel_key=keyboard_policy::label(g_keys,keyboard_policy::Command::cancel);
        v.look = keymap::look_name(g_look);
        v.sharp_now = g_sharp_now;
        v.sharp_next = g_sharp_next;
        v.sharp_locked = g_sharp_locked;
        if (g_menu.on_keys_page()) {
            for (int a = 0; a < keymap::kChangeableCount; ++a) v.key_rows.push_back({keymap::action_label(a), keymap::keys_text(g_keys, a)});
            v.key_note = g_key_note;
        }
        g_menu.draw(w, h, v, g_menu_picture);
    } else {
        quickmenu::Menu::draw_note(w, h, g_note_text, g_menu_picture);
    }
    publish_overlay(&g_menu_picture);
}

void open_menu(const char *why) {

    if (g_menu.is_open()) return;
    if (!reset_system_settings()) return;
    reload_keys_if_changed();
    g_note_text.clear();
    g_key_note.clear();
    g_menu.open();
    sync_menu_stick();
    g_desktop.suppress();
    revoke_gameplay_actions();
    for (auto &buttons : g_pad_buttons) buttons.suppress();
    g_port_gate[0].suspend();g_port_gate[1].suspend();
    g_menu.set_key_rows(keymap::kChangeableCount);
    g_menu_hold.store(true, std::memory_order_release);
    g_menu_opened_ticks = SDL_GetTicks();
    g_cursor.update(g_window);
    if (g_notice_text == kStartNotice) {
        g_notice_text.clear();
        refresh_title();
    }
    std::fprintf(stderr, "[menu] the quick menu opens (%s) at frame %llu; the game waits\n", why, static_cast<unsigned long long>(ps2::frames_run()));
    menu_paint();
}

void close_menu(const char *why) {
    if (!g_menu.is_open()) return;
    if(!g_settings.cancel(set_player_video)) { menu_paint(); return; }
    g_menu.close();
    g_desktop.suppress();
    revoke_gameplay_actions();
    for (auto &buttons : g_pad_buttons) buttons.suppress();
    g_port_gate[0].suspend();g_port_gate[1].suspend();
    menu_paint();  // takes the panel away (shown at once, before the game's next picture)
    refresh_cursor();
    std::fprintf(stderr, "[menu] the quick menu closes (%s) after %.1f s; the game goes on\n", why, (SDL_GetTicks() - g_menu_opened_ticks) / 1000.0);
    g_menu_hold.store(false, std::memory_order_release);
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

void set_notice(const std::string &text) {
    g_notice_text = text;
    g_notice_until = SDL_GetTicks() + 5000;
    refresh_title();
}

bool capture_event(const SDL_Event &e) {
    if (!desktop_input::desktop_event(e) && !controller_input(e)) return false;
    if (e.type == SDL_KEYDOWN && e.key.repeat) return true;
    if (binding_cancelled(e)) {
        g_menu.stop_capture();
        g_key_note = "Nothing changed.";
        menu_paint();
        return true;
    }
    const int input = binding_input(e);
    if (!input) return true;
    std::vector<int> changed;
    std::string message;
    const int action = g_menu.key_row();
    if (!keymap::assign_input(g_keys, action, input, changed, message)) {
        g_key_note = message;  // (it stays waiting)
    } else {
        g_menu.stop_capture();
        g_key_note = message;
        if(!write_key_lines(changed))g_key_note="Not saved: session only. "+g_key_note;
        std::fprintf(stderr, "[menu] keys: %s\n", message.c_str());
    }
    menu_paint();
    return true;
}

// what an entry does; step is -1 or 1 for left and right (Enter and a click go forward)
void menu_command(quickmenu::Command c, int step) {
    using quickmenu::Command;
    switch (c) {
    case Command::none: menu_paint(); return;  // (Quit asked once: the entry shows the question)
    case Command::resume: close_menu("Resume"); return;
    case Command::save: request_quick(ps2::QuickKey::save); return;
    case Command::load: request_quick(ps2::QuickKey::load); return;
    case Command::look: cycle_look(step); break;
    case Command::sharp_2d:
        if (g_sharp_locked) {
            set_notice("Text and menus are set by PS2_SHARP_2D; remove it to choose here");
            break;
        }
        g_sharp_next = (g_sharp_next + step + 3) % 3;
        g_keys.sharp_2d = g_sharp_next;
        rewrite_keys_file([](const std::string &t) { return keymap::with_sharp_2d(t, g_sharp_next); }, "2D art filter");
        set_notice(std::string("Text and menus: ") + keymap::sharp_2d_word(g_sharp_next) + (g_sharp_next == g_sharp_now ? "" : ", used when the game starts the next time"));
        std::fprintf(stderr, "[menu] 2D art %s for the next start (this run: %s)\n", keymap::sharp_2d_word(g_sharp_next), keymap::sharp_2d_word(g_sharp_now));
        break;
    case Command::change_keys: g_key_note.clear(); break;  // (the menu has switched to its keys page)
    case Command::key_edit: g_key_note.clear(); break;     // (the highlighted line waits for a key now)
    case Command::key_save: {
        std::vector<int> actions;
        for(int action=0;action<keymap::kChangeableCount;++action)actions.push_back(action);
        if(write_key_lines(actions))g_key_note="Displayed bindings saved.";
        else g_key_note="Not saved: "+g_keys_save_error+". Session only.";
        break;
    }
    case Command::key_defaults: {
        std::vector<int> changed;
        keymap::restore_default_inputs(g_keys, changed);
        const bool saved=write_key_lines(changed);
        g_key_note = changed.empty() ? "These are the default keys already." : "The default keys are back.";
        if(!saved)g_key_note="Not saved: session only. "+g_key_note;
        std::fprintf(stderr, "[menu] the default keys are back (%zu button%s changed)\n", changed.size(), changed.size() == 1 ? "" : "s");
        break;
    }
    case Command::keys:
        // the menu stays open behind the card (the game keeps holding); the card's own buttons close it when they save or load
        show_key_card("Keys in the quick menu");
        break;
    case Command::quit:
        std::fprintf(stderr, "[menu] Quit the game: the memory card is written, the game ends\n");
        if (!admit_card_shutdown()) return;
        ps2::halt("quit from the quick menu");
        close_menu("Quit the game");  // a game that waits for the menu must go on to see the halt
        return;
    }
    menu_paint();
}

bool handle_hotkey(SDL_Scancode key) {
    switch (key) {
    case SDL_SCANCODE_F2:
        cycle_look();
        if (g_menu.is_open()) menu_paint();
        return true;
    case SDL_SCANCODE_F5: request_quick(ps2::QuickKey::save); return true;
    case SDL_SCANCODE_F8: request_quick(ps2::QuickKey::load); return true;
    case SDL_SCANCODE_F9: request_quick(ps2::QuickKey::report); return true;
    case SDL_SCANCODE_F11:
        toggle_fullscreen();
        if (g_menu.is_open()) menu_paint();
        return true;
    default: return false;
    }
}

bool is_help_key(SDL_Scancode k) {
    const std::vector<int> &keys = g_keys.inputs[keymap::Help];
    return std::find(keys.begin(), keys.end(), static_cast<int>(k)) != keys.end();
}

bool is_menu_key(SDL_Scancode k) {
    const std::vector<int> &keys = g_keys.inputs[keymap::Menu];
    return k == SDL_SCANCODE_F1 || std::find(keys.begin(), keys.end(), static_cast<int>(k)) != keys.end();
}

// Event-owned position in window pixels, including SDL logical-size conversion.
bool menu_pointer_select(const SDL_Event &e) {
    int x = 0, y = 0, ww = 1, wh = 1, pw = 0, ph = 0;
    if (!desktop_input::mouse_event_position(e,g_window,x,y)) return false;
    SDL_GetWindowSize(g_window, &ww, &wh);
    window_pixels(pw, ph);
    return g_menu.select_at(x * pw / std::max(ww, 1), y * ph / std::max(wh, 1));
}

// One semantic consumer for PC navigation, regardless of its physical device.
void native_menu_action(const at1_host_input::RoutedAction &action) {
    using A=at1::input::Action;
    if(action.event.edge!=at1::input::Edge::press)return;
    if(action.event.action==A::menu) {
        if(g_menu.is_open())close_menu("native menu action");
        else open_menu("native menu action");
        return;
    }
    if(!g_menu.is_open())return;
    switch(action.event.action) {
    case A::up:g_menu.move(-1);menu_paint();break;
    case A::down:g_menu.move(1);menu_paint();break;
    case A::left:menu_command(g_menu.side(),-1);break;
    case A::right:menu_command(g_menu.side(),1);break;
    case A::confirm:if(!action.repeat)menu_command(g_menu.choose(),1);break;
    case A::cancel:
        if(action.repeat)break;
        if(g_menu.back())menu_paint();else close_menu("native cancel action");
        break;
    case A::help:if(!action.repeat)menu_command(quickmenu::Command::keys,1);break;
    default:break;
    }
}

// Keys, buttons and the mouse for the menu. True when the event was the menu's (while it is open every key and button is).
bool menu_event(const SDL_Event &e) {
    using A=at1::input::Action;
    using E=at1::input::Edge;
    const bool desktop = desktop_input::desktop_event(e);
    const bool controller = controller_input(e);
    if (desktop && !g_desktop.owns(e)) return false;
    if ((desktop || controller) && !g_desktop.focused()) return g_menu.is_open();
    if (controller && (!g_pads[0] || controller_id(g_pads[0]) != controller_id(e) || g_connection_gate[0].blocked()))
        return g_menu.is_open();
    const auto source = controller ? at1::input::Source::controller : at1::input::Source::desktop;
    const auto queue = [&](A action, E edge = E::press) {
        g_input_dispatcher.menu(action, edge, e.common.timestamp, false, source);
    };
    if (!g_menu.is_open()) {
        if (e.type == SDL_KEYDOWN && !e.key.repeat && is_menu_key(e.key.keysym.scancode)) {
            queue(A::menu);
            return true;
        }
        if (e.type == SDL_CONTROLLERBUTTONDOWN) {
            const int b = e.cbutton.button;
            const bool both = (b == SDL_CONTROLLER_BUTTON_START || b == SDL_CONTROLLER_BUTTON_BACK) &&
                (g_pad_buttons[0].held() & (kSelect | kStart)) == (kSelect | kStart);
            if (b == SDL_CONTROLLER_BUTTON_GUIDE || both) {
                if (both) {
                    // Own the complete chord even if settings recovery
                    // refuses to open the menu; retained Start is not gameplay.
                    g_pad_buttons[0].suppress();
                    g_port_gate[0].suspend();
                    g_input_dispatcher.revoke(at1::input::Source::controller,0);
                    ps2::revoke_native_input(at1::input::Source::controller,0);
                }
                queue(A::menu);
                return true;
            }
        }
        return false;
    }
    const auto move = [&](int step) { queue(step<0?A::up:A::down); };
    if (g_menu.capturing()) return capture_event(e);
    switch (e.type) {
    case SDL_KEYUP:
    case SDL_KEYDOWN: {
        const bool down = e.type == SDL_KEYDOWN;
        const auto k = e.key.keysym.scancode;
        if (down && !e.key.repeat && is_menu_key(k)) {
            queue(A::menu);
            return true;
        }
        using K = keyboard_policy::Command;
        const auto edge = down ? E::press : E::release;
        switch (keyboard_policy::command(g_keys, k, down && e.key.repeat != 0)) {
        case K::up: queue(A::up, edge); return true;
        case K::down: queue(A::down, edge); return true;
        case K::left: queue(A::left, edge); return true;
        case K::right: queue(A::right, edge); return true;
        case K::confirm: queue(A::confirm, edge); return true;
        case K::cancel: queue(A::cancel, edge); return true;
        case K::none: break;
        }
        if (down && !e.key.repeat && !handle_hotkey(k) && is_help_key(k)) queue(A::help);
        return true;
    }
    case SDL_CONTROLLERBUTTONDOWN:
    case SDL_CONTROLLERBUTTONUP: {
        const auto edge = e.type == SDL_CONTROLLERBUTTONDOWN ? E::press : E::release;
        switch (e.cbutton.button) {
        case SDL_CONTROLLER_BUTTON_DPAD_UP: queue(A::up, edge); break;
        case SDL_CONTROLLER_BUTTON_DPAD_DOWN: queue(A::down, edge); break;
        case SDL_CONTROLLER_BUTTON_DPAD_LEFT: queue(A::left, edge); break;
        case SDL_CONTROLLER_BUTTON_DPAD_RIGHT: queue(A::right, edge); break;
        case SDL_CONTROLLER_BUTTON_A: queue(A::confirm, edge); break;
        case SDL_CONTROLLER_BUTTON_B: queue(A::cancel, edge); break;
        case SDL_CONTROLLER_BUTTON_START:
        case SDL_CONTROLLER_BUTTON_GUIDE: queue(A::menu, edge); break;
        }
        return true;
    }
    case SDL_CONTROLLERAXISMOTION:
        if (e.caxis.axis == SDL_CONTROLLER_AXIS_LEFTY) {
            // the left stick moves the highlight once per push
            if (const int step = step_menu_stick(e.caxis.value, g_stick_step)) move(step);
        }
        return true;
    case SDL_MOUSEMOTION:
        if ((e.motion.xrel || e.motion.yrel) && menu_pointer_select(e)) menu_paint();  // only a pointer that moved (not one that the window moved under)
        return true;
    case SDL_MOUSEBUTTONDOWN:
        if (e.button.button == SDL_BUTTON_LEFT && menu_pointer_select(e)) queue(A::confirm);
        else if (e.button.button == SDL_BUTTON_RIGHT) queue(A::cancel);
        return true;
    case SDL_MOUSEBUTTONUP:
        if(e.button.button==SDL_BUTTON_LEFT)queue(A::confirm,E::release);
        else if(e.button.button==SDL_BUTTON_RIGHT)queue(A::cancel,E::release);
        return true;
    case SDL_MOUSEWHEEL:
        for (int n=0, remaining=desktop_input::wheel_vertical(e.wheel); remaining && n<16;
             ++n, remaining += remaining>0 ? -1 : 1) move(remaining>0 ? -1 : 1);
        return true;
    default: return false;
    }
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
        g_notice_text = quickmenu::player_text(n.text, n.russian_text);
        g_notice_until = SDL_GetTicks() + (n.kind == 0 ? 5000u : 6000u);
        // Fullscreen has no title bar. Show a short, nonmodal confirmation
        // for either the menu or the hotkey, without covering an open menu.
        if (n.show_on_picture() && !g_menu.is_open()) {
            g_note_text = g_notice_text;
            g_note_until = SDL_GetTicks() + 2500;
            menu_paint();
        }
        request_audio_notice(n.kind);
        refresh_title();
    } else if (!g_notice_text.empty() && static_cast<Sint32>(SDL_GetTicks() - g_notice_until) >= 0) {
        g_notice_text.clear();
        refresh_title();
    }
    if (!g_note_text.empty() && static_cast<Sint32>(SDL_GetTicks() - g_note_until) >= 0) {
        g_note_text.clear();
        if (!g_menu.is_open()) menu_paint();
    }
}

// PS2_HITCH_LOG=<ms>: SDL_PollEvent also pumps the system's messages and looks for controllers; say when it, or the handling of

int key_card_state() { return g_card.state.load(); }
bool menu_holding() { return g_menu_hold.load(std::memory_order_acquire); }

bool window_overlay_visible() { return g_menu.is_open() || g_overlay_on; }
void set_speed_title(const std::string &title) { g_speed_title=title; refresh_title(); }

} // namespace host_window
