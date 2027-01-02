#include "keymap.hpp"

#include "input/binding_edits.hpp"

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
    return shortcut(input) != Shortcut::none || input == SDL_SCANCODE_ESCAPE;
}

Config defaults() {
    Config c;
    bind_common_inputs(c);
    c.inputs[LeftUp] = {SDL_SCANCODE_W};
    c.inputs[LeftDown] = {SDL_SCANCODE_S};
    c.inputs[Cross] = {SDL_SCANCODE_LCTRL, SDL_SCANCODE_RCTRL, SDL_SCANCODE_BACKSPACE};
    c.inputs[Circle] = {SDL_SCANCODE_RETURN, SDL_SCANCODE_KP_ENTER, SDL_SCANCODE_SPACE, SDL_SCANCODE_E, kMouseMiddle};
    // Pointer activation belongs to the native UI. An unsupported widget must
    // not send an unrelated Square/Triangle action under the cursor.
    c.inputs[Square] = {SDL_SCANCODE_Z};
    c.inputs[Triangle] = {SDL_SCANCODE_TAB, SDL_SCANCODE_T};
    c.inputs[R2] = {SDL_SCANCODE_M};
    c.inputs[R3] = {SDL_SCANCODE_C};
    c.inputs[Select] = {SDL_SCANCODE_F3};
    return c;
}

namespace {
bool pointer_button(int input) {return input==kMouseLeft || input==kMouseRight;}

// Pointer-owned clicks cannot open the menu everywhere. Keep the stored
// buttons and give the menu a route without stealing other binds.
int recover_menu_binding(Config &config) {
    return recover_binding(config, Triangle, pointer_button, is_reserved,
        {SDL_SCANCODE_TAB, SDL_SCANCODE_T, SDL_SCANCODE_F10, SDL_SCANCODE_F12},
        SDL_SCANCODE_A, SDL_NUM_SCANCODES, [](int key) { return *SDL_GetScancodeName(SDL_Scancode(key)); });
}
} // namespace

void parse(const std::string &text, Config &config, std::vector<std::string> &problems) {
    parse_bindings(text, config, problems, [](const auto &, const auto &, const auto &) { return false; });
    if(config.inputs[Triangle].empty())return; // Respect an explicit "triangle = none".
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

bool assign_input(Config &config, int action, int input, std::vector<int> &changed) {
    changed.clear();
    if (action < 0 || action >= kChangeableCount || is_reserved(input)) return false;
    // The native pointer owns these buttons before mapped gameplay.
    if (action == Triangle && pointer_button(input)) return false;
    changed = config.swap_input(action, input, kChangeableCount);
    // Swapping with an unbound action can take the last menu key. Only
    // repair a displaced menu; its row is already part of this save.
    if (std::find(changed.begin(), changed.end(), Triangle) != changed.end())
        recover_menu_binding(config);
    return true;
}

}  // namespace keymap
