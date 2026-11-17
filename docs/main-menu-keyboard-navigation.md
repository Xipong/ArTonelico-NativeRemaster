# Source-owned main-menu keyboard navigation

The original main-menu producer now grants the existing host keyboard-navigation
lease after its first successful render acknowledgement. The lease follows the
authenticated menu generation, not the short-lived pointer hit image. This lets
the user's existing directional bindings navigate the original menu without
turning a held direction into repeated artificial release/press edges.

Source-owner changes, menu exit/recursion, focus loss, viewport changes and an
explicit host revocation retire the lease. A fresh acknowledgement is required
to rearm it. Gameplay and controller mappings outside the admitted menu remain
unchanged. Widescreen admits the same source-owned keyboard lease, but never
publishes a pointer surface: text and panel geometry have different wide coverage,
so a guessed inverse transform would target the wrong rows. Other wide surfaces
retain their existing refusal. Native game input remains the fallback.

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

The existing exact-retail EVD choice producer also grants this lease after a
successful render acknowledgement. Descriptor, generation and group must remain
identical and the original active byte must still be set. Losing focus, changing
viewport, entering a higher-priority menu, consuming a pointer confirmation or
tearing down the native EVD owner revokes it. Expiry of the separate pointer
image does not interrupt a held keyboard direction. Wide EVD remains unsupported;
this change deliberately admits only the wide main-menu keyboard path.

The coordinator fixture exercises 120 advancing frames for each admitted owner,
original selector operands, fresh-ACK requirements and teardown. The host's
existing remapped direction policy is reused, not replaced with synthetic D-pad
press/release sequences or global pad-RAM writes.
