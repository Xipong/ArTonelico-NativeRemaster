# Scene producer-to-DMA provenance

Status: opt-in source-bound packed-sprite assembly evidence, **not complete
scene identity, GPU batch identity or interpolation**.
Enabled with the existing `--scene-capture user-data/report.json` observation.

The scene sprite producer now stages separate 112-byte provenance records.
They do not reuse caption tokens, claims, Canvas objects or replacement logic.
Two overlapping scratch-revision snapshots cover all seven packet qwords. Every
write to any covered qword invalidates the old claim, including a rewrite with
identical bytes (ABA). Scratch invalidation/state loading also invalidates it.
Unrelated writes and the other scratch bank do not invalidate an owner.

At the existing GIF DMA channel delivery boundary, a read-only observer seals
matching staged records against the already selected transfer bytes. A successful
seal creates a trivially-copyable owned message containing the complete mixed DMA
stream and sorted non-overlapping packet claims. It never changes transfer bytes,
qword count, original caption handling or raw GIF fallback. Invalid/partial input,
changed versions/bytes, dynamic libraries and unsupported addresses discard
provenance rather than guessing an association. Every seal attempt is terminal.

The observer records bounded DMA receipts and now transports a separate
`kGifScene` value envelope through EE -> VU -> render. It does not share caption
claims. When a DMA batch has accepted native-caption claims, the established
caption route wins and scene attribution is dropped. Other unsupported paths
(mask/hold, active predecessor/path, external renderer, malformed metadata) use
original bytes through the established GIF route, without scene attribution.

At the actual GIF tag boundary, only a full matching seven-qword packet may
activate provenance for its exact six-qword packed dispatch. The ordinary GS
vertex/kick owner records the resulting two-vertex sprite; it does not alter
registers, vertices, tracing decisions or raster/GPU calls. Equal bytes in a
neighboring packet cannot steal the claim. Every envelope serial is accepted at
most once. State/reset epochs retire old queued attribution as well as pending
producer records. No pointer to guest RAM, scratchpad or an ephemeral message
survives the scoped dispatch; primitive receipts own their values.

`assembled_primitives` provides per-packet assembly observations. The broader
`gif_identity_proven`/`gpu_identity_proven` fields remain false: there is no claim
of complete-scene coverage or retained GPU command/batch association. Camera,
background, slot0 coverage and allocation generations remain separate barriers.

Limits: 64 pending claims per bank, at most 8192 stream bytes per message, and
256 report receipts. Capacity failures are explicit. Diagnostic serial numbers
are never recycled across reset/disable/re-enable; exhaustion refuses new claims.
All mutable bookkeeping belongs to the EE owner. Reports are read after EE join.
Render must eventually receive a value copy, never consult live scratch revisions.

## Checks

```
pytest -q tests/test_scene_provenance.py
AT1_GENERATED=/path/to/raw AT1_ELF=/path/to/boot.elf pytest -q tests/test_scene_capture.py
```

ASan/UBSan checks include all seven qwords, identical-byte reuse, state epochs,
stream mutation, bank isolation, mixed caption-format/raw bytes, ownership copies,
terminal failures, bounded capacity and serial exhaustion. The actual AOT sprite
fixture also seals each of its 16 producer variants through this diagnostic and
checks reported DMA provenance while retaining the original CPU/RAM/SPR equality.
Production `dmac.cpp`, `gif.cpp` and `gs.cpp` pass a Linux C++20 syntax check. Original
caption/raw routing is unchanged and guarded by a source-wiring regression.
No full-game or Windows playthrough acceptance is claimed.

The queue regression links the actual ring implementation and executes extracted
production GIF walker, packed vertex/kick and diagnostic transfer/render owners.
It compares original GS state and draw geometry, checks two-hop value ownership,
identical neighboring packets, all packet splits, active predecessors, duplicate
envelopes, and controlled hold/external fallback. Non-vertex state writes and
hold accounting are controlled fixtures, not a full VIF/GIF/game execution.
There is no Windows or multithreaded playthrough acceptance yet.
