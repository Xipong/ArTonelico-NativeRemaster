# Dormant model ownership transport

This prerequisite does **not** enable Shop widescreen mouse interaction, alter
rendering, supply model bounds, or prove full-frame occlusion. There is currently
no production source caller of `Sender::prepare`. Ordinary DMA/GIF data follows
its existing path. Receipts are render-thread diagnostics, never read by input.

A future reviewed source seam must prove exclusive job ownership before arming
an immutable, bounded snapshot. A snapshot/address match alone is not ownership.
The dormant sender checks each actual channel-1 tag against at most 256 expected
tags, including its address and all 16 bytes. Snapshot capture copies referenced
payloads too, bounded to 128 KiB including tags. The old tag-only prepare API is
removed. CALL/RET depth, RAM extent, SPR, excessive/unterminated chains and the
byte budget fail closed. Snapshot capture must occur after source chain closure.

Before each existing VIF payload transfer, actual address and bytes must match
the next copied payload span. Missing, extra, reordered or modified data cancels
the diagnostic scope. Paused/resumed DMA retains the cursor. The original bytes
still take the original path, even after cancellation; this is validation, not
substitution. A caller changing its own snapshot cannot alter the Sender copy.

This proves comparison to captured bytes, not resource or job ownership. An
unauthorized payload copied into a snapshot is still unauthorized; the future
source seam must establish resource/instance and exclusive batch ownership.
Only ordinary RAM chain mode 0x145 qualifies; MFIFO,
scratch tags, a nonempty initial QWC, or a mismatched TADR are refused.

The token remains active across a real DMAC pause. Completion is emitted only
from `finish(1)`, after the existing VIF-idle marker. On the VU worker that idle
flushes deferred MSCAL before forwarding the end. Held/masked PATH3 cancels a
receipt. Cancellation/reset/load does not change the original DMA bytes.

The render receiver refuses nested/replayed/stale tokens, boundary primitive
carryover, incomplete GIF packets, foreign paths (even without a completed
primitive), excessive vertices, resets, external/trace modes, native bypasses,
and state-service/vblank/present boundaries during capture.
It intentionally rejects PATH2 packets too until
an explicit source-owned state-envelope contract is proved. This means the
current complete Shop model stream is **not admitted** by this prerequisite.
Triangle-strip/fan carryover without a proven reset is likewise refused.

Thread ownership is disjoint: Sender lives on the EE/DMAC thread, Receiver on
the render thread; fixed-size marker copies cross the existing FIFO queues.
No input thread reads Receiver, no polling/fence is added to ordinary frames.
A reset does not rewind serial replay protection. Publication via presented
frame ACK and conservative clipped primitive bounds are still future work.

## Tests and evidence boundary

`python tests/test_model_transport.py` runs three focused ASan/UBSan tests:
- bounded chain capture and ordered payload consumption, including CALL/RET,
  partial spans, changed payload with identical tags, snapshot recapture, missing
  data, cycle/size/SPR/depth/address failures;
- protocol negative cases and the production Ring with separate producer and
  consumer threads; deferred-flush behavior in this test is a modeled contract,
  **not execution of the actual VIF/VU worker**;
- actual production `dmac.cpp` pause/resume, tag mutation after pause, cancel,
  referenced payload mutation after pause, and ordering of begin / existing
  VIF-idle / end messages through production
  Ring. Peripheral VIF stall/idle and interrupt callbacks are explicit test
  boundaries. No original assets are required or included.

A complete actual threaded VIF/VU/GIF replay plus source arming and frame ACK
review is required before any gameplay feature can consume these receipts.

Optional private RAM inputs to `model_snapshot.cpp` exercised the same capture
and consumption code against actual original 1500b8 submission snapshots: one
controlled model: 53 tags / 19072 bytes, duplicate list: 105 tags / 38128 bytes. These
inputs are not embedded or required by public tests. They do not establish
four-model Shop ownership, raster bounds, frame ACK or live performance.
