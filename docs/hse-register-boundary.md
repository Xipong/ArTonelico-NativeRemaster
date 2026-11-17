# HSE register boundary (behavior-preserving refactor)

`at1_hse_hook_contexts.hpp` defines value-only ResetCall, OwnerEntry, OwnerPhase,
AppendCall and FlushCall records. It can be compiled without CPU/runtime headers.
These values contain no RAM pointer, mutable reference or permission to execute
or modify an actor.

`at1_hse_register_bridge.hpp` is the source-specific mapping from const CPU
registers into those values. It distinguishes the full 64-bit saved return
address from the 32-bit return-site check. It performs no guest memory access,
validation, state transition or scheduling.

Existing owner and DMA callback signatures remain unchanged. After their
existing validity checks, callbacks decode the required register context and
perform the same predicates, guest-memory reads and state transitions in the
same order. Copying additional const register fields has no side effect; there
are no eager guest-memory reads. The split of the flush-completion conditional
retains its existing valid-check/cancel behavior before decoding a context.

Lifecycle, source signatures, generation tickets, append ranges, receipt
consumption, original simulation cadence and default-disabled observers retain
their previous behavior. This does not expose a new live callback dispatcher,
mod execution path or feature flag. It only removes raw register-slot knowledge
from the transition predicates so those can be reviewed independently.

Regression checks exercise exact field mapping, high-bit return addresses,
unchanged CPU bytes and CPU-independent event types. The existing actual-source
HSE owner/DMA fixture checks disabled/enabled paths, full original GIF streams,
13 copied sprites, refused submissions and ordered midpoint equivalence.
