# HSE legacy signature boundary

The read-only `at1_hse_source_signatures.hpp` adapter isolates the pinned source
span tables and existing FNV-1a validation from lifecycle and submission state.
It performs the same ordered bounds checks and byte reads, stopping on the first
failure. There is no cache, new flag, allocation, mutation or runtime activation.

Owner validation calls it at the former source-match point. DMA validation keeps
its enabled, owner validation, active and actor-ticket checks in their original
short-circuit order, and still cancels immediately when its source check fails.
The constants and source bytes covered have not changed.

These checks are a boundary for reading the current legacy source, not a native
actor schema or a requirement to rebuild a PS2 image. PC-native representations
may replace that source adapter independently while preserving game behavior.
A matching signature conveys no permission to modify an actor or present a scene.

Regression tests compare the previous algorithm against the adapter over valid,
truncated, null and malformed inputs, exact bounds and deterministic mutations.
The existing actual-source owner/DMA fixture also exercises disabled/enabled
hooks, lifecycle refusal and complete original GIF stream equivalence.
