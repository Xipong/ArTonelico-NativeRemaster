# Pinned source-call adapter

`at1_hse_source_calls.hpp` separates source reset/draw entry and return validation
from actor observation-session transitions. It consumes typed value contexts
rather than CPU registers. Owner alignment/extent, the 32-byte frame, saved
64-bit return address and pinned return site are source conventions, not a native
actor API or requirements for future PC asset/layout formats.

Lifecycle code still performs validity and reentrancy checks first. Draw
completion still checks admission before the adapter's owner/SP/site/saved-RA
checks, then checks current generation and input equality. Bounds, unsigned
stack subtraction, short-circuit order and zero-on-invalid-memory-read behavior
are preserved exactly. The source helpers do not add authorization: using them
without the surrounding lifecycle guards is not sufficient to admit an actor.

No guest writes, flags, scheduler behavior, numeric motion semantics or callback
order changes. The session remains CPU-independent; source-only call conventions
stay outside it. Tests compare against the former predicates over exact bounds,
alignment failures, high return-address bits, null memory, unsigned wrap and
10,000 deterministic combinations. Actual source owner/DMA regression checks
reentrancy, refusals and full emitted-stream parity.
