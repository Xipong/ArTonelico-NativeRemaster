# Explicit actor observation-session transitions

The session now exposes the existing generation operations, receipt discard,
non-consuming peek and bounded receipt publication as named methods. The source
adapter no longer mutates the ledger or retained receipt directly during reset,
draw completion or observation. Transitional references remain for existing
source fixtures; storage is still the original singleton session.

Source checks keep their order. Invalidation disables the source bridge, clears
ownership, resets source reset/draw guards, then discards the receipt. Draw
completion checks sequence capacity **before** reading guest output coordinates;
only then does publication increment the sequence and assign the copied receipt.
The source bridge is single-producer, so no callback or concurrent mutation is
introduced between that capacity check and publication. Publication itself also
refuses exhaustion without changing retained data or availability.

These methods do not authenticate source code, actor/resource allocations or
scene ownership. Source reset and admission guards remain outside the session.
Publication copies already-admitted values; consumption still clears availability
before checking whether the ticket remains current. A stored snapshot therefore
is not proof that its actor is still alive.

Regression tests compare 10,000 deterministic operations with the previous
inline implementation, including interrupted resets, reused slots, receipt
absence, repeated consumption and overflow refusal. Existing actual-source tests
cover reentrancy and complete disabled/enabled HSE/DMA stream parity. No gameplay
feature, new activation path, timing change or full native actor implementation
is introduced by this refactor.
