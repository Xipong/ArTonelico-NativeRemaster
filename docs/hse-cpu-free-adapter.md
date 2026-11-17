# CPU-free source adapter core

`at1_hse_source_adapter.hpp` contains source-call validation, borrowed mapping and
pending records, and the reference to the separate owned observation Session.
It has no CPU/register/runtime-header dependency and no singleton instances.
Canonical Receipt, Reset, Draw and SourceAdapter types keep their namespace and
identity. `at1_hse_owner_hooks.hpp` remains the legacy instrumentation entrypoint:
it owns the same constant-initialized, default-disabled singleton and maps CPU
registers to existing typed contexts.

Context reads are lazy. Each wrapper supplies a noexcept value getter, evaluated
at the exact former register-read point inside its core operation. Disabled or
reentrant early-refusal paths do not evaluate it. Reset completion still clears
its pending record before reading the return context; draw completion still
clears availability/pending draw before reading the phase, even if the pending
scope later fails admission. Capacity remains checked before source output reads.
The getters are internal pure register adapters, not reentrant user callbacks or
a new event-extension interface.

The core can be compiled with only native headers, without a CPU stub or runtime
include path. Portable tests exercise disabled reads and singleton behavior.
An additional controlled test uses the private pinned ELF solely to satisfy the
existing source-signature gate, then checks getter order, full-width return
identity, reset/draw reentrancy refusal and code-drift invalidation. It does not
execute the original game loop or claim a native actor lifetime. The existing
original-source DMA/lifecycle fixture remains the behavioral parity check.

The adapter borrows RAM and its Session, neither of which it owns. One producer,
quiescent configuration and the existing source-specific lifetime constraints
remain required. There is no live activation, new scene ownership, host timing
policy, numerical motion change or public multi-context API. The PC-facing
observation Session remains independent of this source adapter.

## Archived dependency compatibility

The current producer always stages and binds `at1_hse_source_adapter.hpp`.
The archive verifier does not retroactively require that new file from a
pre-split SOURCE or PLAYER. SOURCE checks the archived runtime owner include,
as well as declared canonical/runtime bindings and the staged member. PLAYER
checks canonical/runtime bindings and both the producer and archived resource
transform adapter maps. Any retained reference requires matching bindings;
removing only the outer metadata cannot downgrade a current consumer to legacy.
An unused current project header beside a settled old runtime is not by itself
a runtime dependency.

These checks establish archive consistency, not authenticity of provenance that
an adversary rewrites in its entirety. PLAYER contains no owner source from
which to reconstruct a dependency after all declarations are replaced. No
multi-context, live scene ownership or presentation permission is introduced.
