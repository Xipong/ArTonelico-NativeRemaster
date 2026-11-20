# Source-owned main-menu keyboard navigation

The original main-menu producer now grants the existing host keyboard-navigation
lease after its first successful render acknowledgement. The lease follows the
authenticated menu generation, not the short-lived pointer hit image. This lets
the user's existing directional bindings navigate the original menu without
turning a held direction into repeated artificial release/press edges.

Source-owner changes, menu exit/recursion, focus loss, viewport changes and an
explicit host revocation retire the lease. A fresh acknowledgement is required
to rearm it. Gameplay and controller mappings outside the admitted menu remain
unchanged. Widescreen admits the same source-owned keyboard lease. The main-menu
cap/fill/text mapping now also supports source-bound pointer snapshots, gated by
the actual queued aspect (see `widescreen-main-menu-pointer.md`). Movie/mixed
aspect fallback blocks pointer coordinates without revoking independent source
keyboard ownership. Other wide pointer surfaces retain their existing refusal.
Native game input remains the fallback.

Verification uses the production coordinator and exact-retail transformed AOT,
including 120 advancing frames with actual selector evaluations, native menu
dispatch, recursion, focus loss and stale pointer retirement. It is not a live
Windows/Steam Deck or whole-game navigation claim.

The private fixture must use the output of `instrument_text_units.py`, as stated
by `instrument_dialogue_pointer_units.py`. A raw AOT directory merely named
`retail-2f0a3fe2-text-ascii` is not equivalent: applying the authenticated text
transform restores the expected complete unit hash without weakening any source
guard. Private ELF/AOT data is never included in this change.

## EVD choice menus

Ordinary exact-retail EVD choices grant the existing keyboard lease after a
completed source draw and successful presentation, in 4:3 and widescreen.
This lets a bound movement key (S by default) navigate the choice like the
Down arrow; Enter still confirms through the game's original selector.
Descriptor, generation and group must remain identical and the original active
byte must still be set. Focus loss, viewport changes, higher-priority owners
and native teardown revoke the lease. Expiry of the separate pointer image
does not interrupt a held direction. An aspect fallback can grant the keyboard
lease, but EVD mouse hit testing remains restricted to a matching 4:3 image.

`tests/test_wide_evd_keyboard.py` exercises the shipped coordinator and pinned
native code: a remapped keyboard key changes the native focus, then Enter
returns that row through the original EVD result map. It also checks the 4:3
pointer control, widescreen click refusal, fresh ACK, failed presentation,
focus and original teardown. The CPU fixture does not run a game, renderer,
or hardware input. The broader coordinator fixture retains the 120-frame
lease checks and classic pointer regressions.

## Recipe list and battle command/target stages

Recipe keyboard ownership follows the authenticated allocation/stage generation;
battle ownership additionally follows actor, native turn and command/target
stage. Each requires its own successful source-render acknowledgement. Native
input arbitration or expiry of a recipe pointer image cancels pointer work only,
so holding a remapped direction no longer repeatedly revokes keyboard ownership.
Native exits, actor resets, focus/context changes and failed presentations still
retire the keyboard lease. Wide recipe/battle admit the same source-bound keyboard lease, but publish no
pointer surfaces and skip all pointer setter paths. Their original native
keyboard/controller consumers still run unchanged.

Focused production coordinator/kernel fixtures cover 120 advancing frames in
recipe, battle command and battle target, focus loss/regain, native exit/reset,
original input operands and existing pointer guard matrices. These are bounded
CPU/source tests, not a full playthrough or proof for unobserved game menus.
