# Scene producer-to-DMA provenance

Status: opt-in diagnostic evidence, **not GIF/GPU identity or interpolation**.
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

The current production observer records bounded receipt metadata in the scene
report. It does **not** enqueue this new message to GIF or replace any existing
queue envelope. Consequently `gif_identity_proven` and `gpu_identity_proven`
remain false. These receipts prove producer-to-DMA ownership only; they do not
prove which draw batching or rendered primitive ultimately consumed those bytes.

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
The complete production `dmac.cpp` passes a Linux C++20 syntax check. Original
caption/raw routing is unchanged and guarded by a source-wiring regression.
No full-game or Windows playthrough acceptance is claimed.
