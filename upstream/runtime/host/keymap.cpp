#include "keymap.hpp"


#include <SDL.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <map>
#include <string_view>

namespace keymap {
namespace {

struct Info {
    const char *name;     // the word in keys.ini
    const char *comment;  // the line in keys.ini
};

// One row for every Action, in the order of the enum.
constexpr Info kInfo[ActionCount] = {
    {"dpad_up", "D-pad: navigate menus"},
    {"dpad_down", ""},
    {"dpad_left", ""},
    {"dpad_right", ""},
    {"left_up", "Left stick: move in the field. Hold two directions to move diagonally."},
    {"left_down", ""},
    {"left_left", ""},
    {"left_right", ""},
    {"right_up", "Right stick directions"},
    {"right_down", ""},
    {"right_left", ""},
    {"right_right", ""},
    {"cross", "Jump in the field / Back in game menus (Cross)"},
    {"circle", "Talk / Confirm (Circle)"},
    {"square", "Show or hide the Gallery overlay (Square)"},
    {"triangle", "Open the game menu (Triangle)"},
    {"l1", "the four shoulder buttons"},
    {"r1", ""},
    {"l2", ""},
    {"r2", "Show or hide the current area map (R2)"},
    {"l3", "the sticks pressed in"},
    {"r3", ""},
    {"start", "Start and Select"},
    {"select", ""},
    {"help", "optional key to show a summary of the current bindings"},
};

constexpr int kScancodes = SDL_NUM_SCANCODES;

std::string squash(const std::string &text) {
    std::string out;
    for (unsigned char c : text)
        if (std::isalnum(c)) out += static_cast<char>(std::tolower(c));
    return out;
}

std::string trim(std::string_view s) {
    std::size_t a = 0, b = s.size();
    while (a < b && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    return std::string(s.substr(a, b - a));
}

// The editor and parser use exactly the action names written by the menu.
int action_number(const std::string &name) {
    auto key = trim(name);
    for (char &ch : key) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    for (int action = 0; action < ActionCount; ++action)
        if (key == kInfo[action].name) return action;
    return -1;
}

// every name a key or mouse button may be written with, squashed (lower case, letters and digits only) -> input
const std::map<std::string, int> &names() {
    static const std::map<std::string, int> table = [] {
        std::map<std::string, int> t;
        for (int sc = 1; sc < kScancodes; ++sc) {
            const char *name = SDL_GetScancodeName(static_cast<SDL_Scancode>(sc));
            if (name && *name && !squash(name).empty()) t.emplace(squash(name), sc);
        }
        const auto add = [&](const char *name, int input) { t[squash(name)] = input; };
        add("Ctrl", SDL_SCANCODE_LCTRL), add("Control", SDL_SCANCODE_LCTRL), add("Strg", SDL_SCANCODE_LCTRL);
        add("LCtrl", SDL_SCANCODE_LCTRL), add("RCtrl", SDL_SCANCODE_RCTRL);
        add("Shift", SDL_SCANCODE_LSHIFT), add("LShift", SDL_SCANCODE_LSHIFT), add("RShift", SDL_SCANCODE_RSHIFT);
        add("Alt", SDL_SCANCODE_LALT), add("LAlt", SDL_SCANCODE_LALT), add("RAlt", SDL_SCANCODE_RALT);
        add("Enter", SDL_SCANCODE_RETURN), add("Esc", SDL_SCANCODE_ESCAPE), add("Leertaste", SDL_SCANCODE_SPACE);
        add("KPEnter", SDL_SCANCODE_KP_ENTER), add("NumEnter", SDL_SCANCODE_KP_ENTER), add("NumpadEnter", SDL_SCANCODE_KP_ENTER);
        add("Del", SDL_SCANCODE_DELETE), add("Ins", SDL_SCANCODE_INSERT), add("PgUp", SDL_SCANCODE_PAGEUP), add("PgDn", SDL_SCANCODE_PAGEDOWN);
        add("Caps", SDL_SCANCODE_CAPSLOCK), add("Comma", SDL_SCANCODE_COMMA), add("Period", SDL_SCANCODE_PERIOD);
        add("Semicolon", SDL_SCANCODE_SEMICOLON), add("Minus", SDL_SCANCODE_MINUS), add("Plus", SDL_SCANCODE_EQUALS);
        add("Left Mouse", kMouseLeft), add("LMB", kMouseLeft), add("Mouse1", kMouseLeft), add("MouseLeft", kMouseLeft);
        add("Right Mouse", kMouseRight), add("RMB", kMouseRight), add("Mouse2", kMouseRight), add("MouseRight", kMouseRight);
        add("Middle Mouse", kMouseMiddle), add("MMB", kMouseMiddle), add("Mouse3", kMouseMiddle), add("MouseMiddle", kMouseMiddle);
        add("Wheel Click", kMouseMiddle);
        add("Mouse X1", kMouseX1), add("Mouse4", kMouseX1), add("MouseBack", kMouseX1), add("Mouse Side 1", kMouseX1);
        add("Mouse X2", kMouseX2), add("Mouse5", kMouseX2), add("MouseForward", kMouseX2), add("Mouse Side 2", kMouseX2);
        add("Wheel Up", kWheelUp), add("Mouse Wheel Up", kWheelUp), add("Wheel Down", kWheelDown), add("Mouse Wheel Down", kWheelDown);
        return t;
    }();
    return table;
}

bool lookup(const std::string &text, int &input) {
    const std::string key = squash(text);
    if (key.empty()) return false;
    const auto it = names().find(key);
    if (it == names().end()) {
        // "key 123": a key by its SDL scancode number, which is how keys.ini holds a key that has no name
        if (key.size() > 3 && key.size() <= 6 && key.compare(0, 3, "key") == 0 && std::all_of(key.begin() + 3, key.end(), [](unsigned char c) { return std::isdigit(c) != 0; })) {
            const int number = std::atoi(key.c_str() + 3);
            if (number > 0 && number < kScancodes) {
                input = number;
                return true;
            }
        }
        return false;
    }
    input = it->second;
    return true;
}

}  // namespace

const char *action_name(int action) { return kInfo[action].name; }

const char *look_name(int look) {
    static const char *const names[kLookCount] = {"Crisp", "Crisp + smooth edges", "Soft", "Soft + smooth edges", "Sharp", "Sharp + smooth edges"};
    return names[look < 0 || look >= kLookCount ? 0 : look];
}

const char *look_word(int look) {
    static const char *const words[kLookCount] = {"crisp", "crisp_edges", "soft", "soft_edges", "sharp", "sharp_edges"};
    return words[look < 0 || look >= kLookCount ? 0 : look];
}

namespace {
// The last matching assignment wins. Preserve the surrounding file and its line endings.
template<class Match>
std::string with_line(const std::string &file, Match matches, const std::string &line) {
    std::size_t start = std::string::npos, length = 0;
    for (std::size_t pos = 0; pos < file.size();) {
        auto end = file.find('\n', pos);
        if (end == std::string::npos) end = file.size();
        const auto row = std::string_view(file).substr(pos, end - pos);
        const auto text = trim(row.substr(0, row.find(" #")));
        const auto eq = text.find('=');
        if (eq != std::string::npos && text.front() != '#' && text.front() != ';' && text.front() != '[' &&
            matches(text.substr(0, eq))) {
            // Replace just the assignment, not indentation, inline comments or CRLF.
            start = pos + row.find(text);
            length = text.size();
        }
        pos = end + 1;
    }
    auto result = file;
    if (start != std::string::npos) result.replace(start, length, line);
    else {
        if (!result.empty() && result.back() != '\n') result += '\n';
        result += line + '\n';
    }
    return result;
}

}  // namespace

std::string with_look(const std::string &file_text, int look) {
    return with_line(file_text, [](const auto &name) { return squash(name) == "look"; },
                     std::string("look = ") + look_word(look));
}

bool is_reserved(int input) {
    return input == SDL_SCANCODE_ESCAPE || input == SDL_SCANCODE_F2 || input == SDL_SCANCODE_F5 || input == SDL_SCANCODE_F8 || input == SDL_SCANCODE_F9 || input == SDL_SCANCODE_F11;
}

Config defaults() {
    Config c;
    const auto set = [&](Action a, std::vector<int> inputs) { c.inputs[a] = std::move(inputs); };
    set(DpadUp, {SDL_SCANCODE_UP}), set(DpadDown, {SDL_SCANCODE_DOWN}), set(DpadLeft, {SDL_SCANCODE_LEFT}), set(DpadRight, {SDL_SCANCODE_RIGHT});
    set(LeftUp, {SDL_SCANCODE_W}), set(LeftDown, {SDL_SCANCODE_S}), set(LeftLeft, {SDL_SCANCODE_A}), set(LeftRight, {SDL_SCANCODE_D});
    set(RightUp, {SDL_SCANCODE_I}), set(RightDown, {SDL_SCANCODE_K}), set(RightLeft, {SDL_SCANCODE_J}), set(RightRight, {SDL_SCANCODE_L});
    set(Cross, {SDL_SCANCODE_LCTRL, SDL_SCANCODE_RCTRL, SDL_SCANCODE_BACKSPACE});
    set(Circle, {SDL_SCANCODE_RETURN, SDL_SCANCODE_KP_ENTER, SDL_SCANCODE_SPACE, SDL_SCANCODE_E, kMouseMiddle});
    // Pointer activation belongs to the native UI. An unsupported widget must
    // not send an unrelated Square/Triangle action under the cursor.
    set(Square, {SDL_SCANCODE_Z});
    set(Triangle, {SDL_SCANCODE_TAB, SDL_SCANCODE_T});
    set(L1, {SDL_SCANCODE_LSHIFT, kMouseX2});
    set(R1, {SDL_SCANCODE_F});
    set(L2, {SDL_SCANCODE_Q});
    set(R2, {SDL_SCANCODE_M});
    set(L3, {SDL_SCANCODE_X});
    set(R3, {SDL_SCANCODE_C});
    set(Start, {SDL_SCANCODE_P});
    set(Select, {SDL_SCANCODE_F3});
    set(Help, {});
    return c;
}

std::string input_name(int input) {
    switch (input) {
    case kMouseLeft: return "Left Mouse";
    case kMouseRight: return "Right Mouse";
    case kMouseMiddle: return "Middle Mouse";
    case kMouseX1: return "Mouse X1";
    case kMouseX2: return "Mouse X2";
    case kWheelUp: return "Wheel Up";
    case kWheelDown: return "Wheel Down";
    case SDL_SCANCODE_RETURN: return "Enter";
    case SDL_SCANCODE_ESCAPE: return "Esc";
    case SDL_SCANCODE_KP_ENTER: return "Keypad Enter";
    default: break;
    }
    if (input > 0 && input < kScancodes) {
        const char *name = SDL_GetScancodeName(static_cast<SDL_Scancode>(input));
        if (name && *name) return name;
    }
    return "key " + std::to_string(input);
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
    int number = 0;
    std::size_t pos = 0;
    while (pos <= text.size()) {
        std::size_t end = text.find('\n', pos);
        if (end == std::string::npos) end = text.size();
        std::string line = trim(text.substr(pos, end - pos));
        pos = end + 1;
        ++number;
        const auto bad = [&](const std::string &why) { problems.push_back("line " + std::to_string(number) + " (" + line + "): " + why); };
        if (line.empty() || line[0] == '#' || line[0] == ';' || line[0] == '[') continue;
        // a comment after the value: " # ..."
        if (const std::size_t hash = line.find(" #"); hash != std::string::npos) line = trim(line.substr(0, hash));
        const std::size_t eq = line.find('=');
        if (eq == std::string::npos) {
            bad("not 'name = keys', ignored");
            continue;
        }
        const auto key = line.substr(0, eq);
        const auto name = squash(key);
        const std::string value = trim(line.substr(eq + 1));
        if (name == "look") {
            const std::string v = squash(value);
            int found = -1;
            for (int i = 0; i < kLookCount; ++i)
                if (v == squash(look_word(i)) || v == std::to_string(i)) found = i;
            if (found < 0) bad("look is sharp edges, sharp, crisp, crisp edges, soft or soft edges, ignored");
            else config.look = found;
            continue;
        }

        // Old generated files contained this host shortcut. Keep their other
        // settings and comments intact, but never claim its keys.
        if (name == "menu") continue;
        const int action = action_number(key);
        if (action < 0) {
            bad("unknown name '" + trim(key) + "', ignored");
            continue;
        }
        std::vector<int> inputs;
        const bool none = squash(value) == "none" || value.empty();
        std::size_t from = 0;
        while (!none && from <= value.size()) {
            std::size_t comma = value.find(',', from);
            if (comma == std::string::npos) comma = value.size();
            std::string token = trim(value.substr(from, comma - from));
            from = comma + 1;
            if (token.empty()) continue;  // the comma key itself is written "Comma"
            int input = 0;
            if (!lookup(token, input)) {
                bad("'" + token + "' is not a key or mouse button, that one is ignored");
            } else if (is_reserved(input)) {
                bad("'" + token + "' is reserved by the game and cannot be rebound");
            } else if (std::find(inputs.begin(), inputs.end(), input) == inputs.end()) {
                inputs.push_back(input);
            }
        }
        if (inputs.empty() && !none) {
            problems.push_back("line " + std::to_string(number) + ": nothing usable for " + kInfo[action].name + ", the default stays");
            continue;
        }
        config.inputs[action] = std::move(inputs);
    }
    if(int recovered=recover_menu_binding(config))
        problems.push_back("triangle: pointer clicks cannot open the menu everywhere; added " + input_name(recovered));
}

namespace {

std::string list(const Config &c, int action) {
    std::string out;
    for (int input : c.inputs[action]) out += (out.empty() ? "" : ", ") + input_name(input);
    return out.empty() ? "none" : out;
}

}  // namespace

std::string default_file_text() {
    const Config c = defaults();
    std::string t =
        "# Ar tonelico keyboard and mouse controls.\n"
        "# Edit a binding, save, then return focus to the game. Delete this file to restore defaults on restart.\n"
        "# Use comma-separated SDL key names or 'none'. Names refer to physical key positions.\n"
        "# Mouse inputs include Left Mouse, Right Mouse, Middle Mouse, Mouse X1, Mouse X2, Wheel Up and Wheel Down.\n"
        "# Esc, F2, F5, F8, F9 and F11 are reserved. Invalid entries are logged.\n\n";
    for (int a = 0; a < ActionCount; ++a) {
        if (kInfo[a].comment[0]) t += std::string(a ? "\n" : "") + "# " + kInfo[a].comment + "\n";
        t += std::string(kInfo[a].name) + std::string(12 - std::min<std::size_t>(11, std::strlen(kInfo[a].name)), ' ') + "= " + list(c, a) + "\n";
    }
    t += "\n# F2 cycles crisp, soft and sharp, with or without smooth edges.\n"
         "look = " + std::string(look_word(kDefaultLook)) + "\n";
    return t;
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
    line("Start (pause, press start)", list(c, Start));
    line("Select", list(c, Select));
    line("D-pad (menus)", list(c, DpadUp) + ", " + list(c, DpadDown) + ", " + list(c, DpadLeft) + ", " + list(c, DpadRight));
    line("L3, R3 (sticks pressed in)", list(c, L3) + ", " + list(c, R3));
    t += "\nUse the in-game System menu for PC settings and controls.\n";
    t += "F5 quick save   F8 quick load   F9 save problem report   F11 full screen\n";
    t += "F2 picture look, now: " + std::string(look_name(c.look < 0 ? kDefaultLook : c.look)) + " (sharp + smooth edges, sharp, crisp, crisp + smooth edges, soft, soft + smooth edges)\n";
    t += "On some laptops the F keys need the Fn key held down.\n";
    if (!c.inputs[Help].empty()) t += "This card at once: " + list(c, Help) + "\n";
    return t;
}

const char *action_label(int action) {
    static const char *const labels[kChangeableCount] = {
        "D-pad Up", "D-pad Down", "D-pad Left", "D-pad Right", "Left stick Up", "Left stick Down", "Left stick Left", "Left stick Right",
        "Right stick Up", "Right stick Down", "Right stick Left", "Right stick Right", "Jump / Back", "Talk / Confirm", "Square", "Game menu",
        "L1", "R1", "L2", "Area map", "L3", "R3", "Start", "Select"};
    return action >= 0 && action < kChangeableCount ? labels[action] : action_name(action);
}

std::string keys_text(const Config &config, int action) { return list(config, action); }

namespace {

// the way a key is written in keys.ini: its name when reading that name gives the key back, else "key <scancode number>"
std::string file_name(int input) {
    const std::string name = input_name(input);
    int back = 0;
    if (lookup(name, back) && back == input) return name;
    return "key " + std::to_string(input);
}

}  // namespace

std::string with_inputs(const std::string &file_text, int action, const std::vector<int> &inputs) {
    std::string keys;
    for (int input : inputs) keys += (keys.empty() ? "" : ", ") + file_name(input);
    if (keys.empty()) keys = "none";
    const std::string name = kInfo[action].name;
    return with_line(file_text, [action](const auto &key) { return action_number(key) == action; },
                     name + std::string(12 - std::min<std::size_t>(11, name.size()), ' ') + "= " + keys);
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
