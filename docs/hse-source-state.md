# Source adapter state and the native observation session

Historical extraction checkpoint: its transitional SourceState and mutable aliases
are now replaced by the private [SourceAdapter](hse-source-adapter.md). The
following describes the intermediate step, not the current writable API.

The existing source adapter now groups its borrowed RAM pointer/extent, enable
state and unfinished Reset/Draw records in `SourceState`. Its single inline
instance remains separate from the owned generation and copied receipt storage
in `Session`. The original Reset and Draw types keep their identity.

Compatibility names reference that one instance. Existing callback bodies and
their validation, register-read, cancellation and reentrancy order are unchanged.
This is a storage decomposition, not multiple running adapters: standalone state
values do not configure callbacks, synchronize producers or pin guest RAM.
Copies still borrow the same memory. The native Session has its separate lifetime.

The portable test checks initial values, independent state values, 64-bit return
identities, exact compatibility-reference targets, and the existing invalidation
contract: pending records/ownership/receipt availability are cleared, the borrowed
mapping and monotonic session sequence remain. Source lifecycle/DMA fixtures
remain the behavioral acceptance for callback reentrancy and emitted streams.

There is no new context-selection API, live activation, scene permission, RAM
ownership or cross-binary global-symbol ABI guarantee. Compatibility references
remain internal migration seams, not a new public mod interface.
