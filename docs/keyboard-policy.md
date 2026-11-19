# Shared PC keyboard semantics

The PC menu now reads the same active key assignments as gameplay: Circle is
confirm in this Japanese game, Cross is cancel; D-pad and left-stick directions
navigate. Assignments are live, and PC-menu hints are generated from them rather
than promising fixed WASD/Enter keys after rebinding. Gamepad handling is unchanged.

Escape remains a PC-menu-only emergency back/capture-cancel key. Unassigned
arrows and Enter/Keypad Enter remain navigation/confirm fallbacks so mouse-only
maps can still be edited. If such a fallback is assigned to another action, that
assignment wins and the fallback is disabled. Conflicting hand-edited semantic
bindings do nothing instead of selecting an arbitrary action. Reserved host keys
remain reserved. Holding a navigation key repeats; holding confirm/cancel does
not repeatedly activate or dismiss pages. Gameplay keeps its existing held-state
and game-owned repeat timing, not host OS repeat events.

A focus loss aborts key capture without changing its binding, clears/suppresses
held game input and disarms host hotkeys. Queued keydowns from an unfocused or
foreign window cannot save, load, change look or toggle fullscreen. If keys.ini
vanishes during an edit, its reconstructed base is the current Ar tonelico PC
profile from `keymap::defaults()`.

Qualification: production SDL/keymap policy tests cover reassignment, persistence,
conflicts, fallback, key labels, repeat, focus, window ownership and reserved keys;
Clang 19 syntax checks cover the host window and menu. These are headless checks,
not a live playthrough of every original game menu. Original-game hints still use
the existing source-bound prompt adapter; this change does not enable unverified
prompt hooks or replace unknown game actions with guessed semantics.

## One PC profile and explicit bindings

`keymap::defaults()` is the sole default for startup, new `keys.ini` files and
Restore Defaults. The raw-controller and earlier desktop profiles and their
whole-map migration paths have been removed. Existing files are read as written;
a file does not silently change meaning because it resembles an old stock map.
Editing a binding writes only the changed actions and preserves unrelated lines,
comments and non-binding settings. Choose Restore Defaults explicitly to replace
old bindings with the current PC layout.

Explicit `help = H` and `menu = M` assignments are accepted and reach the same
window hotkey consumers as other keys. They remain unbound by default. These host
actions do not produce gamepad-button presses; F1 remains available independently
of the optional menu binding. The compiled policy test executes the actual
`is_help_key`/`is_menu_key` consumers and verifies save/reload and explicit `none`.

The Controls pages expose the same 24 physical actions in both player and debug
menus. The generic runtime's God of War Roll/Rage macros and their synthetic
right-stick and L3+R3 consumers are removed. Old `roll`/`rage` INI lines are
reported as unknown and ignored; they never become another action. Bindings are
stored by name, and the physical action indices 0–23 remain unchanged. Explicit
L3, R3 and right-stick remaps continue to work. Help/Menu remain independent host
bindings and survive Restore Defaults.

## Authenticated original-menu navigation seam

The host has a separate `KeyboardNavigation` lease, initially disabled. A verified
native System owner can admit it only after render acknowledgement and renew it
while the same owner/header/phase/epoch remains live. Ordinary pointer redraws
must not revoke it: that would turn a held direction into spurious release/press
edges. Focus loss, suppression, renderer/viewport changes and source-owner exit
revoke it; stale/future frame stamps cannot authorize routing.

While admitted, the real D-pad and left-stick bindings feed the original menu's
D-pad input with opposite directions cancelled. Keyboard left-stick motion is
suppressed only for that admitted menu. Outside it, gameplay mappings are
unchanged, and physical controller mapping is untouched. No OS repeat pulses,
guessed selector writes or global WASD-to-D-pad conversion are introduced.
This host seam alone enables nothing until a verified native producer publishes.

The System producer is now connected: first authenticated render ACK admits the
owner/header/phase/host-epoch/viewport lease; source updates renew it without
pointer-image churn. The optional `AT1_SYSTEM_KEYBOARD_SDL=1` mode of
`test_system_original_mouse.py` exercises actual SDL H/L remaps through the
production held-mask policy into all six original `2CD458` settings handlers,
comparing 12 keyboard actions with the original left/right behavior. It retains
108 pointer actions and 120 source-owner renewals, host-revoke/rearm and cancel
checks. The fixture supplies the pressed-input edge, not an emulation of the
game's global repeat generator. Requires the private exact ELF/AOT locally;
neither is published by the test or included in the repository.
