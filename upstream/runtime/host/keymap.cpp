#include "keymap.hpp"

#include <cstdio>
#include <iterator>

namespace keymap {
namespace {

constexpr auto kActionNames = action_names();

const char *action_comment(int action) {
    switch (action) {
    case DpadUp: return "D-pad: navigate menus";
    case LeftUp: return "Left stick: move in the field. Hold two directions to move diagonally.";
    case RightUp: return "Right stick directions";
    case Cross: return "Jump in the field / Back in game menus (Cross)";
    case Circle: return "Talk / Confirm (Circle)";
    case Square: return "Show or hide the Gallery overlay (Square)";
    case Triangle: return "Open the game menu (Triangle)";
    case L1: return "the four shoulder buttons";
    case R2: return "Show or hide the current area map (R2)";
    case L3: return "the sticks pressed in";
    case Start: return "Start and Select";
    case Help: return "optional key to show a summary of the current bindings";
    default: return nullptr;
    }
}

}  // namespace
}  // namespace keymap

#include "input/key_bindings.inl"

namespace keymap {
bool is_reserved(int input) {
    return input == SDL_SCANCODE_ESCAPE || input == SDL_SCANCODE_F2 || input == SDL_SCANCODE_F5 || input == SDL_SCANCODE_F8 || input == SDL_SCANCODE_F9 || input == SDL_SCANCODE_F11;
}

Config defaults() {
    Config c;
    c.inputs[DpadUp] = {SDL_SCANCODE_UP};
    c.inputs[DpadDown] = {SDL_SCANCODE_DOWN};
    c.inputs[DpadLeft] = {SDL_SCANCODE_LEFT};
    c.inputs[DpadRight] = {SDL_SCANCODE_RIGHT};
    c.inputs[LeftUp] = {SDL_SCANCODE_W};
    c.inputs[LeftDown] = {SDL_SCANCODE_S};
    c.inputs[LeftLeft] = {SDL_SCANCODE_A};
    c.inputs[LeftRight] = {SDL_SCANCODE_D};
    c.inputs[RightUp] = {SDL_SCANCODE_I};
    c.inputs[RightDown] = {SDL_SCANCODE_K};
    c.inputs[RightLeft] = {SDL_SCANCODE_J};
    c.inputs[RightRight] = {SDL_SCANCODE_L};
    c.inputs[Cross] = {SDL_SCANCODE_LCTRL, SDL_SCANCODE_RCTRL, SDL_SCANCODE_BACKSPACE};
    c.inputs[Circle] = {SDL_SCANCODE_RETURN, SDL_SCANCODE_KP_ENTER, SDL_SCANCODE_SPACE, SDL_SCANCODE_E, kMouseMiddle};
    // Pointer activation belongs to the native UI. An unsupported widget must
    // not send an unrelated Square/Triangle action under the cursor.
    c.inputs[Square] = {SDL_SCANCODE_Z};
    c.inputs[Triangle] = {SDL_SCANCODE_TAB, SDL_SCANCODE_T};
    c.inputs[L1] = {SDL_SCANCODE_LSHIFT, kMouseX2};
    c.inputs[R1] = {SDL_SCANCODE_F};
    c.inputs[L2] = {SDL_SCANCODE_Q};
    c.inputs[R2] = {SDL_SCANCODE_M};
    c.inputs[L3] = {SDL_SCANCODE_X};
    c.inputs[R3] = {SDL_SCANCODE_C};
    c.inputs[Start] = {SDL_SCANCODE_P};
    c.inputs[Select] = {SDL_SCANCODE_F3};
    c.inputs[Help] = {};
    return c;
}

namespace {
bool pointer_button(int input) {return input==kMouseLeft || input==kMouseRight;}

// Old in-game edits could replace Tab/T with only pointer-owned clicks. Keep
// the stored buttons and give the menu a route without stealing other binds.
int recover_menu_binding(Config &config) {
    auto &menu=config.inputs[Triangle];
    if(menu.empty() || !std::all_of(menu.begin(),menu.end(),pointer_button))return 0;
    const auto free=[&](int input) {
        return !is_reserved(input) && std::none_of(std::begin(config.inputs),std::end(config.inputs),
            [input](const auto &keys){return std::find(keys.begin(),keys.end(),input)!=keys.end();});
    };
    for(int key:{SDL_SCANCODE_TAB,SDL_SCANCODE_T,SDL_SCANCODE_F10,SDL_SCANCODE_F12}) {
        if(free(key)) {menu.insert(menu.begin(),key);return key;}
    }
    for(int key=SDL_SCANCODE_A;key<SDL_NUM_SCANCODES;++key) {
        if(free(key) && *SDL_GetScancodeName(SDL_Scancode(key))) {menu.insert(menu.begin(),key);return key;}
    }
    return 0;
}
} // namespace

void parse(const std::string &text, Config &config, std::vector<std::string> &problems) {
    parse_bindings(text, config, problems, [](const auto &, const auto &, const auto &) { return false; });
    if(int recovered=recover_menu_binding(config))
        problems.push_back("triangle: pointer clicks cannot open the menu everywhere; added " + input_name(recovered));
}

std::string default_file_text() {
    return default_layout(defaults(), "Ar tonelico", "Esc, F2, F5, F8, F9 and F11");
}

std::string card_text(const Config &c) {
    std::string t = "Ar tonelico controls (game window active)\n\n";
    const auto line = [&](const std::string &label, const std::string &keys) { t += label + ":  " + keys + "\n"; };
    line("Walk (up, left, down, right)", list(c, LeftUp) + ", " + list(c, LeftLeft) + ", " + list(c, LeftDown) + ", " + list(c, LeftRight));
    line("Jump in the field", list(c, Cross));
    line("Back in menus / Finish PC settings", input_name(SDL_SCANCODE_ESCAPE));
    line("Area map (show / hide)", list(c, R2));
    line("Gallery overlay (Square)", list(c, Square));
    line("Game menu", list(c, Triangle));
    line("Talk / Confirm", list(c, Circle));
    line("L1", list(c, L1));
    line("R1", list(c, R1));
    line("L2", list(c, L2));
    return t + common_card_lines(c,
        "\nUse the in-game System menu for PC settings and controls.\n"
        "F5 quick save   F8 quick load   F9 save problem report   F11 full screen\n");
}

const char *action_label(int action) {
    static const char *const labels[kChangeableCount] = {
        "D-pad Up", "D-pad Down", "D-pad Left", "D-pad Right", "Left stick Up", "Left stick Down", "Left stick Left", "Left stick Right",
        "Right stick Up", "Right stick Down", "Right stick Left", "Right stick Right", "Jump / Back", "Talk / Confirm", "Square", "Game menu",
        "L1", "R1", "L2", "Area map", "L3", "R3", "Start", "Select"};
    return action >= 0 && action < kChangeableCount ? labels[action] : action_name(action);
}

bool assign_input(Config &config, int action, int input, std::vector<int> &changed, std::string &message) {
    changed.clear();
    if (action < 0 || action >= kChangeableCount) return false;
    // The native pointer owns these buttons before mapped gameplay. Accepting
    // either here would remove the last usable binding on an active surface.
    // Hand-written profiles remain readable, as do the other mouse buttons.
    if (action==Triangle && pointer_button(input)) {
        message = input_name(input) + " is used by the native pointer. Press another key.";
        return false;
    }
    if (is_reserved(input)) {
        message = input_name(input) + " belongs to the program. Press another key.";
        return false;
    }
    const std::vector<int> old = config.inputs[action];
    if (old.size() == 1 && old[0] == input) {
        message = std::string(action_label(action)) + " already has " + input_name(input) + ".";
        return true;
    }
    // what moves to the other button: the keys this line had (without the one it takes)
    std::vector<int> moved;
    for (int k : old)
        if (k != input) moved.push_back(k);
    config.inputs[action] = {input};
    changed.push_back(action);
    std::string swapped;
    for (int other = 0; other < ActionCount; ++other) {
        if (other == action) continue;
        std::vector<int> &keys = config.inputs[other];
        if (std::find(keys.begin(), keys.end(), input) == keys.end()) continue;
        keys.erase(std::remove(keys.begin(), keys.end(), input), keys.end());
        if (other < kChangeableCount)  // (Help only loses the key)
            for (int k : moved)
                if (std::find(keys.begin(), keys.end(), k) == keys.end()) keys.push_back(k);
        changed.push_back(other);
        std::string what;
        for (int k : moved)
            if (std::find(keys.begin(), keys.end(), k) != keys.end()) what += (what.empty() ? "" : ", ") + input_name(k);
        swapped += std::string(" ") + action_label(other) + (what.empty() ? " lost it." : " got " + what + ".");
    }
    if(recover_menu_binding(config) && std::find(changed.begin(),changed.end(),Triangle)==changed.end())
        changed.push_back(Triangle);
    message = std::string(action_label(action)) + " now has " + input_name(input) + "." + swapped;
    return true;
}

}  // namespace keymap
