# Mouse interaction with the native PC settings child

The native PC settings page now supports clicking its **actually displayed
text rows**. Resolution, fullscreen, presentation FPS, cursor and restart-scale
rows use the existing forward-step command; Apply and Back retain their existing
transaction semantics. Right click backs out of the active PC child. Accepted
mouse commands select PC input prompts. No global pad pulse, guessed widget
ordinal or direct settings-file mutation is introduced.

## Source and presentation ownership

Only `draw_native_list`'s authenticated PC child can collect a candidate. The
existing exact widget/source checks still run. Bounds come from the successful
native glyph quads for rows 1–7, not the whole panel or enlarged row padding.
Header, status note, row gaps and blank panel space are not activation regions.
The source-text witness, owner/header, host epoch, viewport revision, geometry,
aspect and generation travel with the immutable image.

Collection is not permission to click. The existing modal Coordinator seals the
candidate with that render job's frame ID, receives the render thread's success
ACK, then publishes it on the EE thread. The render thread never reads guest RAM.
Failed/unacknowledged images are not interactive. The PC child takes priority
over hidden parent menus; other game's widescreen pointer refusals are unchanged.

Hit tests use the same normalized fitted viewport as existing pointer consumers.
For native wide rendering, exact quarter-pixel edges use `x'=80+3*x/4` in the
640×448 domain. They do not use the rounded GPU dispatch box or invent an
854-wide input space. Existing SDL/letterbox handling remains upstream.

## Action and revocation

The authenticated native `update_page` accepts a row only while the shown owner
and text remain current, clocks agree, the fully visible page has no pending
host request, and focus/aspect/viewport still match. It writes only the owned
selector row and calls the existing asynchronous host command path. Simultaneous
original pad input wins. Duplicate clicks cannot queue multiple settings actions.

Changed text/geometry, focus, viewport, fade, pending transaction, reset, page
close or failed presentation revoke stale clicks. Refused clicks are not saved
for later replay. If the native renderer/font/page admission fails, original
keyboard/controller widgets remain available and no invisible mouse targets
are published. The seventh root entry is now also clickable when its native label is actually
shown. Unrelated game menus, hover selection and click-to-move are not enabled.

## Verification

`python tests/test_native_pc_mouse.py` runs the real PC draw owner, modal
Coordinator, render-thread ACK, pointer queue, page update and host request
consumer with controlled RAM/font/submission boundaries. It covers all settings
command rows, Apply/Back, 4:3/wide geometry, precise outside edges, duplicate and
stale input, changed text/geometry, failed presentation/submit, focus, viewport,
fade, pending transactions and closing the page. Optional
`AT1_PC_MOUSE_SANITIZE=1` enables ASan/UBSan.

The exact-retail System AOT fixture separately retains lifecycle/selector/font
consumer regression coverage. These are CPU/source tests, not a claim of live
Windows gameplay or physical mouse acceptance.

## Entering from the original System menu

The existing original list hook runs once per widget. The six original rows
still run unchanged. Only the final appended PC settings text widget is admitted
for native replacement, with an authenticated owner, exact widget bytes and the
next null sentinel. The existing DMA flush seals the preceding original draw
before native submission. No guessed original-font rectangle is used.

The displayed Russian label receives its own root-tagged presentation snapshot.
A primary click chooses row 6 and enters through the existing `begin` transaction.
Source changes, focus/viewport changes and stale ACKs refuse the click as for the
child page. Right click is not advertised at this root scope; original keyboard
and controller input retain their original System handlers. Missing native font
or renderer keeps the original PC label and keyboard/controller entrance.

## Wheel adjustment

Wheel over one of the five displayed value rows now adjusts that setting:
semantic wheel-up steps forward and wheel-down steps backward. SDL FLIPPED
conventions are normalized before the native queue. The fitted viewport and
exact shown glyph bounds are reused; blank areas, Apply, Back and the root label
never perform a wheel action. Only the PC child advertises wheel ownership;
existing user wheel bindings remain available when no such owner is shown.

Multiple queued wheel events produce at most one host transaction before a new
presented image is admitted. Original pad input wins, and the normal source,
geometry, focus, presentation and lifecycle guards apply to wheel commands too.

The optional real SDL State path is enabled with `AT1_PC_WHEEL_SDL=1`,
`SDL2_INCLUDE_DIR` and `SDL2_LIBRARY` when running `test_native_pc_mouse.py`.
It drives actual SDL normal/flipped events through viewport normalization, the
production queue and native settings consumer, including user-binding fallback.

## All six original System settings

The six original captions now support click-to-select and wheel-up/down to
adjust. This includes the three toggles, two bounded 0–100 settings and the
three-state cyclic option. Their original action handlers, clamps, wrapping and
feedback call still execute. Twelve source-pinned pressed-word reads receive a
one-shot, owner-bound direction; shared pad RAM and unrelated menus are unchanged.
Original keyboard/controller input and repeat state take priority over a mouse
command. A new click or wheel event requires a fresh presented image.

Geometry comes from the original type-0 sprite producer's actual 80-byte GS
packet, after source widescreen processing. The list scope binds each caption
widget and sprite descriptor to its authenticated System owner. Packet origin,
nonzero texture state, fully visible alpha, final native-label submission and
successful render ACK must all match. Missing/skipped/transparent sprite packets
have no targets. This is not a guessed whole-row rectangle: the sixth selection
box extends over other UI and is deliberately not used. Original arrow sprites
and dragging the volume bars are not advertised as mouse targets yet.

`test_system_original_mouse.py` executes the real sprite packet producer and
original System action bodies. Its physical-pad oracle comparison covers all
six actions, both directions, selection-only clicks, bounds/clamps/wraps and
both aspect modes. Additional checks exercise source mutation, missing and
transparent packets, moved geometry and non-replay. It requires the exact private
ELF and generated source via `AT1_ELF` and `AT1_SYSTEM_MENU_GENERATED`.

## Authenticated keyboard navigation

A successful PC/root presentation ACK grants a separate keyboard-navigation
lease. Authenticated native update/prepare owners renew it while owner, header,
phase, host epoch, viewport and focus remain valid. Consuming a pointer image or
moving the selection does not pulse this lease. Root/child transitions, release,
reset, owner loss, focus/suppression and stale clocks revoke it. A host-side
revocation cannot be resurrected by renewal: another successful ACK is required.
The host uses this scope for actual remappable keyboard directional bindings,
while retaining original selector/repeat semantics and gamepad behavior.

The CPU fixture checks 120 consecutive source-owner renewals without a pointer
surface, explicit host revoke, fresh-ACK re-admission and coordinator cancellation.
These are source/CPU checks, not physical Steam Deck or live Windows validation.


## Visible original System arrows

The selected original System row's visible left/right arrows are now clickable.
Left uses the real type-0 sprite packet; right uses the original flipped-sprite
wrapper and its final packet, not a guessed mirror of the left hitbox. The exact
widget/descriptor witnesses, selected row, visibility, source context, final
packet alpha and render ACK must agree. Hidden arrows are never advertised.
A visibility/source change after ACK invalidates the queued click; restoring it
does not replay stale input. Actions still use the existing one-shot original
left/right handler seam, preserving clamp, wrap and feedback behavior.

`tests/test_system_arrows.py` executes the original AOT sprite/wrapper and all six
original action handlers. It compares 72 mouse-arrow cases against actual pad
input in 4:3 and widescreen, plus missing/transparent packets, changed visibility,
stale source and non-replay. The targeted test passes ASan/UBSan; it is not a live
Windows, Steam Deck or game-screen test. Volume-bar dragging is still separate.



## Original System volume: native click and drag

Both original volume controls now accept click-to-position and held left-button
movement. This is not a simulated D-pad loop. The input chooses a value in
0..100 and the scoped original volume handler retains its store, clamp and game
feedback. Keyboard/controller input wins over a pending pointer gesture.

The hit region comes from the actual central packet emitted by the original
nine-slice background, authenticated through its widget, all nine descriptors,
caller stack and source-pinned producer. The original fill interval is derived
from the bound widget layout, not the changing fill width or a guessed screen
rectangle. Only a fully open, fully opaque, successfully presented track is
interactive. The narrow visible central strip is currently the admitted hit
area; animated/opening tracks intentionally fall back to original controls.

The SDL transport captures one source-owned target per physical press. Movement
cannot switch volume rows; it clamps at the original endpoints. Release keeps
the final position even when it races the next presentation. Focus loss,
viewport change, foreign owner/geometry, missing button state, leaving the fitted
viewport, source mutation or keyboard/controller input cancels capture. Ordinary
mouse bindings and non-drag menu clicks retain their existing behavior.

Validation: `test_system_volume.py` executes the original wrapper, nine-slice
producer and volume handlers with the private ELF/AOT; 24 volume gestures and
72 original arrow comparisons pass (9110 assertions) under ASan/UBSan in both
4:3 and widescreen. `test_pointer_drag.py` covers capture transport and real SDL
mouse events without a game. Existing System page, keyboard policy and host
input lifecycle tests also pass. These are source/CPU/SDL fixtures, not live
Windows/game/GPU acceptance; no interim game build was produced.
