#pragma once

// The keyboard and mouse layout of a window run (docs/keys.md): which key or mouse button works which button of the console's
// controller, the key file the player can edit (keys.ini), and the key card made from what is in force.

#include "input/key_layout.hpp"

namespace keymap {

constexpr int ActionCount = Help + 1;
struct Config : Bindings<ActionCount> {};

// PC Settings > Controls edits only physical actions; Help is file-only.
constexpr int kChangeableCount = Select + 1;
// Swap the selected input with the action's previous bindings. Return false for
// reserved inputs. The edited action comes first in the list of changed lines.
bool assign_input(Config &config, int action, int input, std::vector<int> &changed);

}  // namespace keymap
