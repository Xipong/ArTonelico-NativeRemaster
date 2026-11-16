# Mouse events retain their own hit-test position

The host/PC menu previously used `SDL_GetMouseState` while processing queued
clicks and hover events. If the pointer moved before a queued click was handled,
the click could activate a different row at the later cursor location.
Menu selection and the visible PC-entry hit test now use the coordinates carried
by that specific event. No cursor warp or global input polling is introduced.

SDL renderers with a logical size transform mouse events into logical rendering
coordinates. Both the host menu and the native game's `State -> PointerBridge`
path now reverse that transformation with `SDL_RenderLogicalToWindow` before
their existing window/drawable/viewport hit tests. Button, motion and SDL 2.26+
wheel positions share the same helper. No logical renderer means coordinates
are unchanged; unsupported events/windows are refused. The fitted viewport still
rejects letterbox clicks rather than clamping them into a selectable row.

Host-menu wheel navigation now respects `SDL_MOUSEWHEEL_FLIPPED`, matching the
existing game-input direction policy. Direction is reduced without negating
the raw integer, so even extreme synthetic values cannot overflow.

This fixes event delivery and coordinate correctness in existing consumers.
It does not enable arbitrary game widgets or implement click-to-move.

`python tests/test_mouse_event_coordinates.py` uses official SDL2 headers and a
real dummy-video window/software renderer. Tests cover a cursor moved after an
event, foreign-window refusal, logical-size conversion, 4:3 letterboxing in a
wide window, the actual native PointerBridge center coordinates, wheel position
and normal/flipped wheel directions. `SDL2_INCLUDE_DIR` and `SDL2_LIBRARY` can
provide the SDK explicitly. No live game or physical mouse acceptance is claimed.
