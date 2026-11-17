# Owned actor observation session

`at1_hse_actor_session.hpp` owns the generation ledger, retained receipt,
receipt-availability bit and observed draw sequence in a CPU-independent object.
Separate instances have separate storage. `take` preserves the previous
one-shot behavior: consume availability before checking the current generation,
and leave the caller output untouched on refusal.

The existing source adapter keeps one inline session instance. Transitional
references preserve its existing field names and all reset/draw source checks.
Guest-memory borrowing, source-signature validation, stack/return-address checks
and default-disabled activation remain in that source adapter, not the session.
The existing invalidate assignment order is unchanged; serial generations and
observed sequence still persist across invalidation as before.

This is an actor **observation** session, not the complete native game actor.
Tickets still identify observed source slots; equal numeric tickets from two
instances are not globally unique native handles. Callers must not exchange
receipts across sessions or infer scene/resource ownership from a snapshot.
The source adapter currently uses only its original singleton. No multi-session
runtime feature, native actor execution, callback routing or new flag is added.

Portable tests exercise independent instances, invalidation, interrupted reset,
reused-address refusal and output preservation. Existing actual-source tests
exercise source reentrancy and disabled/enabled singleton lifecycle, complete
GIF parity and copied DMA receipts. Original game behavior remains the oracle;
rebuilding a PS2 image is not a requirement of the PC architecture.
