# Extra source observation interface

`observe_extra_source` is a read-only source adapter with explicit Extra session metadata, cached parent scope, Title context and Extra framework witness. It returns object/scope/phase data only. The coordinator supplies its existing generation afterward; owner selection, lifetime mutations, draw evidence, keyboard leases and presentation acceptance remain outside the adapter.

The child kind has the same implicit enum representation and ordinal values. Each existing child-specific depth and selected-row restriction is retained. Title parent scope is observed at the same short-circuit position as before, using the shared framework depth from the Title context rather than a duplicate independently mutable depth field. Root Extra and child-pending observation remain distinct branches. No generic broader admission rule replaces them.

The original source frame/return chain, callbacks, popup descriptor, exact label pointers and parent-availability phase are preserved. Selector cell/mode semantics are unchanged. The complete coordinator implementation outside `extra_binding` is byte-identical to its parent.

Tests use the frozen original Extra body and frozen original Title-parent body with independent legacy read helpers. Differential cases cover Load availability, child kinds (including out-of-range values without inventing new policy), rows, pending/depth combinations, byte mutations across both objects, all selector flags, truncation and context changes. Existing actual-source nested-child/ACK regressions remain required.

The new source header and its mirror are appended to the central ordered dependency profiles. No native PC value component gains a source-memory or CPU dependency.
