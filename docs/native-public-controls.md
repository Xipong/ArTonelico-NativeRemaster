# Public PC controls entry

The public native PC root now contains Continue, Settings, Controls, and Exit.
Controls opens the existing keyboard/mouse binding editor, not the developer
menu and not a second binding implementation. The same capture, reserved-key
validation, conflict handling, persistence, and confirmed defaults restoration
remain owned by the host input/keymap path.

Back returns to the originating public or developer menu and restores its
Controls selection. Leaving/reopening the menu clears capture and confirmation
state. Settings and the original game's System/Audio pages are unchanged.

`tests/test_public_controls.py` exercises the actual rendered mouse hit region,
capture ownership, defaults confirmation, Back, reopen, public Settings/Exit,
and the existing developer-menu path under ASan/UBSan. It is not a Windows
gameplay or hardware-input acceptance test; no full build was performed.

## Public action scope

The public editor exposes the 24 physical actions from `DpadUp` through
`Select`: four directions for each stick/D-pad and the actual controller
buttons. Upstream `Roll` (stick mirroring) and `Rage` (L3+R3 macro) are not
Ar tonelico actions and are no longer advertised here. They remain supported
in existing custom `keys.ini` files and the developer editor.

Public Restore defaults updates only those 24 displayed bindings. Existing
macro, Help, and Menu bindings are preserved, including their file lines.
The developer editor retains its prior 26-binding restore behavior. Ordinary
binding assignment keeps the existing conflict/swap semantics; this change
does not delete or reinterpret custom mappings at startup.

## Explicit save / retry

Controls also offers Save displayed bindings between Defaults and Back. This
retries persistence without rebinding a key or resetting defaults, and saves
only the displayed action scope (24 public / 26 developer). Success and failure
are shown in the controls panel; this action does not change in-memory bindings.
The existing automatic save on assignment remains.

The host keeps the disk snapshot from its last successful load/save. A file
changed, removed, or created externally since that snapshot blocks persistence
instead of overwriting the external edit. A session without a readable baseline
must load it first. On an external-edit conflict, the panel tells the player to
reopen the PC menu; the next reload is forced even if the external edit preserved
the file timestamp. Reopening reloads disk bindings, replacing session-only edits.

## Public controls typography

Only the public Controls page now shares the public PC Settings glyph renderer
and theme. Fixed captions use Russian when the private font has been fully
prepared; an unavailable/incomplete font keeps the honest English bitmap
fallback. Real action names, assigned inputs, and diagnostic messages remain
actual runtime text, not invented translations or fixed key labels.

The layout computes a responsive visible-row count, uses separate measured
columns, and clips at UTF-8 character boundaries with space for glyph ink.
All rows remain reachable through scrolling. Defaults, Save, Back, capture,
and pointer hit regions share the rendered geometry. Tiny/zero-sized output
withdraws hit regions instead of retaining stale geometry. The developer
Controls page remains the existing bitmap layout.

Tests cover 320x240 through 2560x1440, including Steam Deck 1280x800, English
fallback, complete/incomplete font setup, long UTF-8 labels, all 24 row hit
regions, footer actions, and zero-size/reopen. Offscreen layout was inspected
with a local test font; this is not Windows GDI or in-game visual acceptance,
and does not claim a 1:1 recreation of the original game's battle typography.

## Bounded public Settings panel

The public root and PC Settings panel now keep their rendered width/height
inside the available surface even when an error contains a very long Unicode
path. Diagnostic text no longer controls the whole panel's width or scale.
Short surfaces scroll the actionable rows around the current selection, show
a range indicator, and prioritize the actual status and navigation hint over
secondary explanatory text. Hit testing maps only the visible source rows;
clipped footer text cannot act as an offscreen Apply or Cancel row.

Close, reopen, and zero-sized output withdraw stale hit geometry. Text fitting
is linear in input length instead of repeatedly decoding long paths. The
original game System page and its settings transaction are unchanged.
