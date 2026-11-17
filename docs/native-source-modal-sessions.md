# Shared source-modal lifecycle state

The existing lifecycle class is now named `SourceModalSession` and is used by separate Title, Extra and Movie instances. Its operations and stored fields are unchanged. The header filename remains `at1_source_title_session.hpp` to avoid needless staging/receipt path churn; no old C++ type alias is retained.

This class stores only source object/entry identity, readiness and child-pending status. It does not read memory, validate a caller, own generation counters, resolve parent scope, clear content caches, or grant input. Those responsibilities remain in each source adapter/coordinator path.

The adapters have matching metadata operations but **not identical close policy**. Title's existing terminal path uses `end`, clearing identity/readiness while leaving pending true. Extra and Movie terminal paths use `reset`, clearing pending as before. Their source-qualified begin/ready and child/media suspend/return paths map to the same pre-existing value operations. Extra's existing teardown still resets its child sessions and their independent map/cache state. No parent/child instances are shared.

The existing exhaustive lifecycle test remains 597,871 observations. Additional three-instance checks preserve independent identities, readiness and pending state, and explicitly distinguish Title `end` from Extra/Movie `reset`. The source-observation differential fixture is updated only for the renamed C++ type. Actual source-handler/ACK/media-suspension regressions remain unchanged.

No callbacks, source guards, phase transitions, generations, map/cache semantics, supported screens or input features are added or removed.
