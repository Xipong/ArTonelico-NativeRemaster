# Explicit observation-session storage

The source bridge no longer exports mutable namespace references named `ledger`,
`retained`, `have_receipt` or `draw_sequence`. Storage remains in the same inline
session object, with unchanged lifetime and default initialization. Read-only
observation uses `completed_sequence`; source fixtures use current/owns/peek
rather than reaching through the former aliases.

This completes the storage migration without making a new game feature. Session
methods still operate only on observed-generation and receipt data. The session
is not a security boundary, and its state remains available to explicit test
setup. No cross-session ticket authentication, native resource ownership or game
execution authority is implied. The adapter still has exactly one runtime
instance; there is no new multi-session mode.

Tests verify the adapter instance address remains stable across reset/invalidate,
independent native instances, unchanged one-shot consumption, exact source-call
predicates, and original disabled/enabled HSE/DMA streams. The provisional-range
fixture now obtains its current ticket and sequence through the session API; its
source matching, copied-packet and wrapper-completion assertions are unchanged.
