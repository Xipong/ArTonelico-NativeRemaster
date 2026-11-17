# HSE observed EE-store revisions (not live ownership)

`at1_hse_write_revisions.hpp` is a single-EE-thread bounded ledger for up to
64 RAM intervals. A completed source append can record a stamp; every observed
overlapping write invalidates that stamp even if it writes the identical bytes.
A new observation session changes epoch, so rewinding/reusing a range cannot
revive an earlier session's stamp. Invalid ranges/capacity or revision exhaustion
fail closed. No allocation, guest mutation, production wiring or live activation
is added.

The test replaces only `note_scratch_write` in the actual production
`ps2/memory.hpp` with a test-local observer and executes its unchanged inline
8/16/32/64/128-bit stores. Slow-store destinations are controlled RAM-copy stubs,
not the full memory/MMIO implementation. It checks cached/uncached RAM aliases,
RAM mirrors, same-value writes, overlapping/boundary ranges, epochs, capacity,
and a deliberate uninstrumented-native-write counterexample.

This proves **only observed EE-store history**, not exclusive producer ownership.
A same-value native `memset` bypass remains invisible in the test by design.
Direct `fast<T>()` pointers / `store(void*)`, direct calls to slow-store helpers,
DMAC SPR-to-RAM, GS image readback, IPU bulk output, SIF/CDVD copies, native
memory/LZR/resource routines, and loaded EE libraries need separately proven
coverage before any live claim. Existing world-registry revision tracking is
not reused as HSE identity. The ledger does not authenticate buffer allocation,
camera, scene boundaries, asynchronous handoff, or full frame order.

Revisions must be captured **after** expected append writes and rechecked before
accepting that original range's immutable submission. This helper is not yet
wired to the provisional range adapter; simply adding a counter to an incomplete
set of writers would not close the identical-byte foreign-writer/rewind gap.
