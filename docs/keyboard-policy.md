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
profile, not the legacy upstream controller layout.

Qualification: production SDL/keymap policy tests cover reassignment, persistence,
conflicts, fallback, key labels, repeat, focus, window ownership and reserved keys;
Clang 19 syntax checks cover the host window and menu. These are headless checks,
not a live playthrough of every original game menu. Original-game hints still use
the existing source-bound prompt adapter; this change does not enable unverified
prompt hooks or replace unknown game actions with guessed semantics.

## Legacy-profile persistence

An untouched old stock map still upgrades only in memory on load. On the first
explicit binding edit, the full effective migrated map is written, preserving
comments and non-binding settings. This prevents the edited file from ceasing to
match stock and reverting the remaining gameplay keys at the next launch.
Already-custom profiles still write only changed actions, so unrelated external
file edits are preserved. Tests reload both old stock profiles after a single
Square reassignment and compare every gameplay binding with the live profile.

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
