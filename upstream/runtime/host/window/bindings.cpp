#include "session.hpp"
#include "controls_internal.hpp"
#include "input/binding_edits.hpp"
#include <cstdio>

namespace host_window {

static keymap::BindingEdits g_pending_key_lines;

void refresh_cursor() {
    if(g_window)g_cursor.update(g_window);
}

void publish_key_bindings() {
    at1_host_input::publish(g_keys);
    const bool showing_bindings = g_notice_text == kStartNotice;
    const auto hint = [](int action, const char *english, const char *russian) {
        return std::string(quickmenu::player_text(english, russian)) + " [" + keymap::keys_text(g_keys, action) + "]";
    };
    kStartNotice = hint(keymap::R2, "Map", "Карта") + "  "
        + hint(keymap::Cross, "Jump / Back", "Прыжок / Назад") + "  "
        + hint(keymap::Circle, "Confirm", "Подтвердить") + "  "
        + hint(keymap::Triangle, "Game menu", "Меню игры");
    if (showing_bindings) g_notice_text = kStartNotice;
}

}  // namespace host_window

#include "window/binding_store.inl"

namespace host_window {

void load_keys(bool create_if_missing) {
    // A failed read leaves pending in-session swaps available for retry.
    if (load_bindings(create_if_missing)) g_pending_key_lines.clear();
}

// the lines of keys.ini for these buttons, written with the keys now in force (comments and every other line stay as they are)
bool write_key_lines(const std::vector<int> &actions) {
    // A failed swap is still live. Retry both rows even if the player
    // picks the same key again (no new changes), or edits another binding.
    return g_pending_key_lines.commit(actions, [](const auto &rows) {
        publish_key_bindings();
        return rewrite_keys_file([&](const std::string &text) {
            return keymap::edited_file_text(text, g_keys, rows);
        }, "new keys");
    });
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
        (event.type == SDL_KEYDOWN && !event.key.repeat && event.key.keysym.scancode == SDL_SCANCODE_ESCAPE);
}

} // namespace host_window
