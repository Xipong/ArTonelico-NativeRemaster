# Controls: from an SDL event to the game tick

To change a binding, start with the host keymap. To change what a **game menu** accepts, start with its [source selector and picture](native-pointer-ui.md), not the global keymap. A binding can be valid even when no widget accepts a click. [Device legends and cursor](native-pc-input-prompts.md) follow different rules again.

## Bindings and host controls

[keymap::defaults()](../../../upstream/runtime/host/keymap.cpp) supplies startup, new `keys.ini` files and explicit Restore Defaults. Either Ctrl or Backspace jumps in the field (Cross). Esc backs out of the active game menu and finishes PC Settings. It never jumps in the field. M shows or hides the current area map (R2). Enter, keypad Enter, Space, E or middle mouse talks or confirms (Circle). Tab or T opens the game menu (Triangle). P is Start, F3 Select, Z Square and F1 the host quick menu. The first page in **PC Settings → Game & display settings → Advanced display → Controls** shows the map, jump, confirm and game menu with their active bindings. Existing files are read as written, never migrated because they resemble a previous stock layout. The [Controls editor](../../ui/settings/native-system-menu.md#controls-and-developer-tools) exposes 24 physical actions. Help and Menu are separate, initially unbound host bindings, not game buttons. `roll` and `rage` are not aliases.

The [host keyboard policy](../../../upstream/runtime/host/keyboard_policy.hpp) reads active D-pad/left-stick, Circle and Cross assignments. In the PC menu Esc remains an emergency Back/capture-cancel key; unassigned arrows and Enter/keypad Enter are fallbacks. Another assignment defeats its fallback, ambiguous semantics do nothing, and reserved keys stay reserved. Only navigation repeats. Focus loss aborts capture and disarms hotkeys. For wheel capture use the same vertical direction decoder as gameplay, including `SDL_MOUSEWHEEL_FLIPPED`; horizontal/zero is not a binding. Edit only the requested actions, preserving comments and unrelated settings. Checked read failure is not an absent file: keep in-memory bindings; save via a checked same-directory temporary and atomic replacement. Do not truncate the last usable map. Tests: [host key policy](../../../tests/input/test_host_keyboard_policy.py), [safe reload](../../../tests/input/test_keymap_safe_reload.py), [atomic save](../../../tests/input/test_keymap_atomic_file.py), [retry after failure](../../../tests/input/test_keymap_retry_save.py).

## Follow a press, release or lost action

1. [sdl_input_events.hpp](../../../upstream/runtime/host/sdl_input_events.hpp) classifies events and window, reads the coordinates of **that event** and normalizes wheel direction. Do not poll a later cursor position to decide what was clicked. [window.cpp](../../../upstream/runtime/host/window.cpp) resolves bindings as events arrive; `drain_native_actions()` delegates routing to the ordered [InputDispatcher](../../../upstream/runtime/host/input_dispatcher.hpp) for `game`, `menu` or `pointer`. Releases never activate menu rows. Binding capture and host shortcuts are separate consumers.
2. [Timeline](../../../native/at1_input_events.hpp) records digital changes by source and port. One owner releasing cannot release another owner’s hold. At the [simulation boundary](../../../upstream/runtime/runtime/src/system.cpp), original pad buttons see `down | pressed` once per tick: a short tap survives; two taps in the same tick remain distinct in `Frame.events` but not as two original pad edges. Axes, trigger pressure and connectivity are sampled at the boundary. Replay reproduces the recorded pad states, not missing sub-tick history; it blocks live game and pointer actions.
3. Focus loss, menu transitions and device disconnect revoke the relevant owners. `revoke` discards even a completed but unconsumed tap. Reset, load and replay changes also clear old pointer/keyboard leases. Overflow neutralizes state; if a single physical event fans out to multiple actions, **stop the whole event** after the reset. Keyboard suppression lasts to release; the [controller port gate](../../../native/at1_input_lifecycle.hpp) waits for neutral buttons and sticks. Quick-menu admission and focus-return suppression block pointer commands too. A click already staged for a game selector must be cleared on host publication revocation, not merely removed from the host queue.
4. A displayed original menu grants `KeyboardNavigation` a two-frame lease for arrows. The matching viewport and focus must stay current. Keyboard D-pad and left-stick bindings cancel opposite directions and keep the original repeat timing. The acknowledged PC modal also owns Escape through a pending host edit or redraw. A real focus, viewport or modal lifetime change retires that pending key. See [menu-by-menu checks](../menus/README.md).

On port 0, hold Select then press Start for the PC menu. `SelectGate` delays controller Select 300 ms; a release without the chord produces an 80 ms pulse. A recognized chord revokes pending game actions even if menu opening fails; it cannot undo past ticks. A mapped keyboard Select has no such delay. The physical Select state participates in the return-to-neutral guard.

Each newly opened controller also has its own connection gate. Both ports wait for physically released buttons/triggers and neutral sticks before admitting the new device to gameplay; port 0 applies the same rule to the PC menu and input-activity hints. Polling reconciles missing release events. This gate is independent of the shared focus/menu gate, so a controller held during connection does not suppress a valid keyboard action on port 0. Reconnect resets the Select chord and menu-stick history; the first fresh press after neutral is usable. If both ports were occupied, an already connected spare fills a freed port without needing to be unplugged again. A controller already assigned to the other port stays there.

## Match a test key to a displayed source

In an isolated PLAYER with default keys, `AT1_INPUT_EDGE_TRACE_QA=1` and
`AT1_RENDER_TAIL_TRACE=first:last` add three records to the deferred timing
journal. Use isolated taps, with no competing scripted holds in the measured
interval. `AT1_INPUT_MAP_KEY_FRAME_QA=N` queues one synthetic `M` tap when the
window sees renderer source N. It requires the focused test window and normal
gameplay controls. Use the default binding `M` → R2. The optional
`input-qa-enqueue` record brackets SDL enqueue. `a` is N and `b` records
the down flag in bit 1 and enqueue success in bit 0. Keep N and its successors
inside the trace range and require both accepted keyboard edges. This route
uses the game window's SDL queue and does not inject a system-wide key.

| Record | Evidence | `a` | `b` |
| --- | --- | --- | --- |
| `input-sdl-key` | SDL millisecond timestamp for a non-repeat key in the window controller path; `begin` and `end` bracket the nearby tick sample | `SDL_KeyboardEvent.timestamp` | high 32 bits `SDL_GetTicks()`, bit 16 down, low 16 bits scancode |
| `input-ee-latch` | digital desktop D-pad or R2 edge in the game input batch | exact input sequence | high 32 bits dispatcher ticks, bit 31 press, bits 16–30 native action, low 16 bits pad buttons |
| `input-sio2-response` | first port 0 poll returning a changed D-pad/R2 mask | monitored button mask | full returned buttons |
| `input-sio2-poll` | every valid port 0 `0x42` response, with `AT1_INPUT_EDGE_TRACE_QA=2` | monitored button mask | full returned buttons |

The host `input-sdl-key` frame is the last renderer marker. Use the midpoint
of its monotonic bracket and subtract the unsigned 32-bit difference between
the nearby SDL tick and the event timestamp in milliseconds. Report timer
resolution and bracket width with this estimate of the SDL queue time. Match
one key and action by direction, edge, order and the bounded timestamps.
Discard ambiguous matches. EE latch then SIO2 poll are guest delivery evidence. The
picture posted at the same EE vblank was drawn before that latch. Use the
first later source with a verified effect, such as a changed area-map region
relative to a no-input run. Join that exact token's native Present bracket
to the unique, non-dropped Windows display event for the same process and
swapchain. An inactive private desktop can establish SDL acceptance and EE/ACK
timing. It does not establish visible display. An injected SDL event excludes
device and operating-system ingress, and ETW does not measure optical response.

## Verify and stage a change

Run `python -m pytest -q tests/input/test_native_input_events.py tests/input/test_native_action_queue.py tests/input/test_host_input_lifecycle.py` from the repository root. These cover tick projection, event order, revocation, focus, device changes and SDL routing. SDL legs need `sdl2-config` or `SDL2_INCLUDE_DIR` and `SDL2_LIBRARY`; an SDK skip is not input acceptance. Exercise the changed menu/action in a PLAYER with an isolated profile to verify the result.

Do not use one list of files for three different jobs:

- [input_source_profiles.py](../../../tools/input_source_profiles.py) defines ordered **receipt inputs** and Windows **staging maps**. EVD, Desktop, Recipe desktop (adds Shop), standalone Recipe, and Battle differ. Headers can belong to staging or byte identity without being translation units. Compile canonical native sources directly; run [staging/receipt tests](../../../tests/input/test_input_profile_receipts.py).
- [native_input_link_profiles.py](../../../tests/native_input_link_profiles.py) defines fixture **link inputs**. In the PC-mouse fixture System and Coordinator implementations are included by the fixture itself; do not link them twice. SDL keymap linkage remains conditional. Check [compiler-command parity](../../../tests/input/test_native_input_link_profiles.py).
- [instrument_input_identity.py](../../../tools/instrument_input_identity.py) binds UI/name/caption snapshots to the exact local helper digest map. Regenerate stale snapshots before apply; do not relax identity checks. Producer self-consistency is not a signature. [Identity regression](../../../tests/test_instrument_input_identity.py).
