# Dormant partial bulk-write invalidation

The runtime now has an optional atomic bulk-write epoch and **two** actual
observation scopes:

1. CDVDFSV `read_to_ee`: both streamed native-disc callbacks and buffered fallback
   are inside one scope when the admitted destination size is nonzero.
2. SIF `other_data`: the clipped IOP-to-EE payload copy and its synchronous reply
   are inside one scope when the clipped copy size is nonzero.

There is no production `configure_at_quiescent_boundary(true)` caller or HSE replay consumer. The
observer defaults off. The ordinary disabled path only tests the enable flag;
it retains no RAM pointers and changes no bytes, channels, scheduling, replies,
CPU budget or guest clock. Other CDVD return/status/clock writes and other SIF
copy paths are **not covered** by this checkpoint.

When explicitly enabled in a test, entry and exit advance a saturating atomic
epoch and a concurrent writer count. Snapshots are refused while a tracked write
is in flight, while configuration is held fixed. Nested scopes and exceptions
leave balanced counts. Saturation permanently refuses snapshots instead of
wrapping. All shared observer state uses sequentially consistent atomics; no
callback, allocation, lock or audio-thread work is introduced.

This is conservative invalidation, not a packet-address ownership ledger: an
observed unrelated bulk write also invalidates continuity. A zero-size transfer
does not invalidate it. A snapshot is only an observation token, **not a lock or
permission to read/replay mutable guest RAM**; a new writer can always begin
after validation. A consumer still needs immutable copies and separately proven
lifetime/ordering. Configuration is not exposed in UI/environment settings.

**Configuration precondition:** the caller must externally establish quiescence
of every instrumented writer before calling `configure_at_quiescent_boundary`.
Disabled-born scopes intentionally do not increment counters, preserving the
inactive fast path. Atomics alone cannot make enabling during such a scope safe.
A deterministic counterexample test demonstrates that invalid use can return a
nonzero stamp while an off-born scope is alive; this is explicitly NOT protected
configuration-race behavior. No runtime caller currently performs enable.

Tests compile the actual modified source functions with controlled disc/IOP
services and compare enabled/disabled bytes and reply behavior, clipping,
streamed/fallback reads and zero-length cases. A separate threaded test exercises
an in-flight writer, quiescent configuration changes, nesting, unwinding and exhaustion.
Both complete changed translation units pass Linux GCC syntax-only checks.
Full IOP scheduling, physical Windows gameplay and all runtime writers are not
proven. SIF's remaining paths, CDVD status writes, native PCM/resource writers,
ELF reload and raw pointers remain explicit blockers for complete coverage.
