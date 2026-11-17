# Source-owned Status keyboard navigation

Status is native main-menu ID 8, not an alias of the parent menu or Equipment.
The adapter observes the exact retail `2bf3bc -> 2c3d34` dispatch (return
`2bf3c4`), its 87,152-byte stack allocation, constructor return `2c3d98`, and
native teardown `2c3e24`. It never replaces game input results or writes pad bits.

The existing bounded native-framework ledger (`13cc38` / `13cd68`) establishes
which nested screen owns input. Authentication includes the self pointer,
all four lifecycle callbacks and all five init/update pairs registered by the
original constructor. An unknown nested object suspends navigation; returning
to the parent requires a new presented draw, not merely restored RAM.

A completed draw `2c2784 -> 2c2a5c` must have the original `13cd50` caller,
matching framework scope, correct stack frame and Status object in saved r18.
Only its immutable presented-frame ACK enables keyboard navigation. This is a
keyboard-only owner in both 4:3 and widescreen. No guessed pointer rectangles
or global key bypass are introduced. Equipment and Status share bounded storage
because their main-menu dispatches create mutually exclusive stack lifetimes;
allocation generations prevent one screen's ACK from granting another access.

## Focused evidence

`tests/test_desktop_pointer_coordinator.py` executes exact transformed observer
seams and the original Status tab consumer `2c3ef4`, stitched to its original
cross-unit epilogue at `2c4000..2c401c`. Left/right change the native tab index;
cancel produces its original return result without modifying the pad word.
Tests cover both aspect modes, no invented pointer surface, long-lived held
navigation, nested unknown modal suppression, callback mutation, fresh-ACK
requirements and native teardown. The pre-existing Equipment and other owner
cases remain in the same executable.

`tests/test_menu_keyboard_instrumentation.py` checks exact-source composition
with and without Recipe, full-unit drift/duplicate-hook rejection and staged
runtime source provenance. No game build or release package is produced.

This is not a claim that every Status submenu, controller combination, save,
shop, or full gameplay session has been visually/play tested. Host key remapping
and focus policy remain in the existing host keyboard layer. Native art, text
layout and mouse hit regions are separate work.
