# Canonical source-to-directory row

`asset_directory.source_row(original)` is the shared pure metadata projection
used by export, the snapshot selection validator and preflight. Stable source
coordinates, IDs, codec and decoded digest remain distinct from edited bytes.
It computes the same ten fields in the same insertion order, with the same
`.lzr` suffix removal and archive ancestry as the earlier inline implementations.

It is not an admission function. Existing callers retain kind/codec checks,
source binding, size/hash/path/collision validation and payload verification in
their previous order. Unsupported or malformed inputs do not become admitted
because a dictionary can be constructed. The helper does no IO or decoding.
Each call returns a new dictionary, retaining the original borrowed ancestry
list semantics. Input metadata must not be mutated during a call/iteration;
this is not an asynchronous ownership receipt or a deep immutable snapshot.

The original snapshot validation AST is checked by inlining this pure helper in
the regression, preserving the previous semantic pin rather than replacing it.
Tests also cover root/nested identity/LZR paths, field order, missing-key error
order, unchanged input and existing import/snapshot/preflight behavior/bounds.
No game asset bytes or runtime loader changes are included.
