#pragma once

// The keyboard and mouse layout of a window run (docs/keys.md): which key or mouse button works which button of the console's
// controller, the key file the player can edit (keys.ini), and the key card made from what is in force.

#include "input/key_layout.hpp"

namespace keymap {

constexpr int ActionCount = Help + 1;
struct Config : Bindings<ActionCount> {};

// PC Settings > Controls edits only physical actions; Help is file-only.
constexpr int kChangeableCount = Select + 1;
const char *action_label(int action);                      // "Square", "Left stick Up", "Select"
// Gives `input` (a key or mouse button) to `action`, which loses the keys it had. A button that already had `input` swaps: it gets the keys
// `action` had. Returns false and a reason in `message` when the input belongs to the program. Otherwise `message` says what happened and
// `changed` holds every action whose keys are different now (the one asked for first).
bool assign_input(Config &config, int action, int input, std::vector<int> &changed, std::string &message);

}  // namespace keymap
