#pragma once

// The keyboard and mouse layout of a window run (docs/keys.md): which key or mouse button works which button of the console's
// controller, the key file the player can edit (keys.ini), and the key card made from what is in force.

#include "input/key_layout.hpp"

namespace keymap {

// What a key can do. The first 16 are the pad's buttons in the order of the controller layout in window.cpp.
enum Action {
    DpadUp, DpadDown, DpadLeft, DpadRight,
    LeftUp, LeftDown, LeftLeft, LeftRight,      // left stick, pushed all the way
    RightUp, RightDown, RightLeft, RightRight,  // right stick, pushed all the way
    Cross, Circle, Square, Triangle,
    L1, R1, L2, R2, L3, R3,
    Start, Select,
    Help,  // a key for the key card (none by default)
    ActionCount
};

struct Config {
    std::vector<int> inputs[ActionCount];
    int look = -1;             // the picture look (F2) written in keys.ini, -1 when the file has no 'look' line
};

// PC Settings > Controls edits only physical actions; Help is file-only.
constexpr int kChangeableCount = Select + 1;
const char *action_label(int action);                      // "Square", "Left stick Up", "Select"
// Gives `input` (a key or mouse button) to `action`, which loses the keys it had. A button that already had `input` swaps: it gets the keys
// `action` had. Returns false and a reason in `message` when the input belongs to the program. Otherwise `message` says what happened and
// `changed` holds every action whose keys are different now (the one asked for first).
bool assign_input(Config &config, int action, int input, std::vector<int> &changed, std::string &message);

}  // namespace keymap
