# Source-owned main-menu keyboard navigation

The original main-menu producer now grants the existing host keyboard-navigation
lease after its first successful render acknowledgement. The lease follows the
authenticated menu generation, not the short-lived pointer hit image. This lets
the user's existing directional bindings navigate the original menu without
turning a held direction into repeated artificial release/press edges.

Source-owner changes, menu exit/recursion, focus loss, viewport changes and an
explicit host revocation retire the lease. A fresh acknowledgement is required
to rearm it. Gameplay and controller mappings outside the admitted menu remain
unchanged. This does not broaden the coordinator's existing widescreen admission:
unsupported wide main-menu geometry still falls back to the original input path.

Verification uses the production coordinator and exact-retail transformed AOT,
including 120 advancing frames with actual selector evaluations, native menu
dispatch, recursion, focus loss and stale pointer retirement. It is not a live
Windows/Steam Deck or whole-game navigation claim.

The private fixture must use the output of `instrument_text_units.py`, as stated
by `instrument_dialogue_pointer_units.py`. A raw AOT directory merely named
`retail-2f0a3fe2-text-ascii` is not equivalent: applying the authenticated text
transform restores the expected complete unit hash without weakening any source
guard. Private ELF/AOT data is never included in this change.
