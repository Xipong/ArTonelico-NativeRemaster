# Source-bound Load slot keyboard navigation

Load uses the original slot-selection loop shared with Save, but it must not
borrow Save's ownership or presented frame. Only mode 2, phase 2 is admitted.
The existing Save path remains mode 3, phase 2.

## Source boundary

The original main-menu caller returns at `2bf34c` into Load wrapper `30c3e0`.
The wrapper owns 32 bytes of stack and calls `30c098` with mode 2, returning at
`30c438`. The shared loop adds 32 bytes. Admission checks that exact 64-byte
relationship, the wrapper's saved caller at entry SP minus 16, the loop's saved
return at loop SP plus 24, the existing main-menu frame and the live singleton.
The source wrapper exit `30c4d4` retires ownership. Save retains its independent
16-byte wrapper, return `30c548`, 48-byte total and exit `30c578`.

The singleton mode is sealed into the immutable submitted binding. Switching
mode, singleton, source stack, phase, focus or framework nesting revokes the
lease; restoring memory does not restore an old ACK. Only a fresh completed
original draw and successful presentation can grant it again. The keyboard
lease works in wide/aspect-fallback modes, without exposing pointer geometry.
Formatting, overwrite, actual load/save, progress and unknown phases remain
closed. No disk I/O or game-state load is executed by this adapter.

## Evidence

The native coordinator fixture executes the original `30bd4c` input handler,
not a substitute. Both modes exercise all 12 slots, both aspect modes, occupied
and empty records, up/down wrapping and confirm/cancel: 384 input cases.
Empty Load slots reject confirm through the original handler; occupied Load
slots and Save slots return the original selection result. The fixture stops
at that result and does not dispatch the disk reader/writer or transition into
loaded game state. The slot-preview and sound endpoints are explicit boundaries.

Negative cases include cross-mode loop returns, wrong loop stack, mode drift,
unknown nested modal, failed presentation, focus loss and source teardown.
Source instrumentation continues to pin the complete retail ELF/unit hashes
and exact seam words. This is focused source/runtime validation, not a complete
playthrough or a packaged game build.
