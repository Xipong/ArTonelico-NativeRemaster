# Host input lifetime and mouse acceptance

The SDL/window owner now shares one input-admission boundary for keyboard,
controller actions and the native mouse-command queue. While the quick menu
or focus-return release guard blocks gameplay, a mouse click cannot bypass it
and select a row on the game thread. The bridge's published environment is
blocked too. Releasing and clicking again resumes normal source-bound pointer
handling; blocked clicks are not replayed later.

Losing focus suppresses physical controller gameplay for the entire unfocused
period, not just until the first idle poll. Explicit `PS2_PAD_SCRIPT` automation
retains its documented background mode. Return from a menu/focus loss requires
buttons and sticks to be neutral; sticks use an approximately 8000-unit neutral
band so real-device jitter cannot trap the release guard.

Each port owns a resettable Select delay. Disconnect resets its held/combo/tap
state, so a replacement controller cannot inherit a Select press. Time zero and
SDL's 32-bit millisecond rollover are handled without sentinel collisions.
Select+Start suppresses a previously pending short tap as well as the current
hold. The original 300 ms delay and 80 ms short-press duration remain unchanged.

Disconnecting port 0 restores actual configured keyboard labels. Connecting an
idle controller does not steal prompts: its first accepted action selects its
family again. No custom binding, controller mapping or unknown-device fallback
is rewritten. Direct native keycap GPU submission remains disabled; the existing
source-bound original packet path is unchanged.

Mouse coverage is still the verified native consumers: dialogue advance,
eligible visible choices/menu rows, crafting/recipe and battle selections.
This change does **not** claim universal mouse navigation, click-to-move,
unrecognized-widget activation or live Windows/game acceptance. The mouse is
not turned into a global confirmation button just because it is connected.

## Targeted verification

`python tests/test_host_input_lifecycle.py` compiles real production host headers
against SDL2 and runs an SDL dummy-video window, without game data or a visible
desktop. It checks Select hold/tap/combo, reconnect, clock rollover, actual
activity-family changes, blocked/accepted mouse commands, normalized center
coordinates, duplicate clicks, letterbox refusal and focus revocation.
`SDL2_INCLUDE_DIR` and `SDL2_LIBRARY` support explicit official headers/library;
otherwise `sdl2-config` is used. Missing SDKs skip the compiled case explicitly.
The second test verifies that window.cpp actually uses those tested guards.
