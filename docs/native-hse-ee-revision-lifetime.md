# Observed EE writes between HSE append and submission

The actual pinned HSE wrapper / normal PATH3 fixture now also exercises a
**test-only** revision adapter around the existing dormant DMA hooks. A temporary
header records one bounded revision stamp after each completed 112-byte source
append. Before an overlapping immutable submission is accepted, every as-yet
undelivered range must retain its stamp. After successful delivery its copied
bytes no longer depend on the mutable source address; those old stamps are not
used to reject later buffer reuse.

The fixture's EE store service reports each actual source store to the already
published ledger. This is controlled source execution, not a claim that every
runtime writer is instrumented. Production HSE headers, memory helpers and
render paths remain unchanged.

Four runs demonstrate the distinction:

- Normal actual source streams at X=320/321/322 retain their independent complete
  GIF oracle, 13 copied sprite packets and ordered midpoint equivalence.
- A same-value observed `st32` into the final undelivered sprite before the late
  flush rejects the provisional batch without changing the original GIF bytes.
  Failed output and independent owner-receipt behavior retain their assertions.
- The same observed write after immutable delivery does not invalidate copied
  packet data; all positive stream/midpoint checks still pass.
- A same-value raw native `memcpy` before delivery bypasses this EE lane and is
  deliberately accepted. This counterexample is an explicit remaining coverage
  gap, not a safe live behavior or permission to activate interpolation.

Actual source flushes and double-buffer reuse are retained. The additional
adapter is bounded by the fixture's existing 64-copy / 8192-byte submission
limits; it is not a new general-purpose unchecked DMA parser. No GPU run,
full-scene/camera ownership or asynchronous scheduler coverage is claimed.
Only authored test and documentation are published, never original assets or
captured packets.
