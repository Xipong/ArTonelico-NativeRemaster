# Dormant model ownership transport

This prerequisite does **not** enable Shop widescreen mouse interaction, alter
rendering, supply model bounds, or prove full-frame occlusion. There is currently
no production source caller of `Sender::prepare`. Ordinary DMA/GIF data follows
its existing path. Receipts are render-thread diagnostics, never read by input.

A future reviewed source seam must prove exclusive job ownership before arming
an immutable, bounded manifest. A manifest/address match alone is not ownership.
The dormant sender checks each actual channel-1 tag against at most 256 expected
tags, including its address and all 16 bytes. Unexpected/mutated/reordered/missing
tags cancel the scope. The manifest does not establish immutability of
referenced payloads; the future source seam must prove that separately.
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

`python tests/test_model_transport.py` runs focused ASan/UBSan tests:
- protocol negative cases and the production Ring with separate producer and
  consumer threads; deferred-flush behavior in this test is a modeled contract,
  **not execution of the actual VIF/VU worker**;
- actual production `dmac.cpp` pause/resume, tag mutation after pause, cancel,
  and ordering of begin / existing VIF-idle / end messages through production
  Ring. Peripheral VIF stall/idle and interrupt callbacks are explicit test
  boundaries. No original assets are required or included.

A complete actual threaded VIF/VU/GIF replay plus source arming and frame ACK
review is required before any gameplay feature can consume these receipts.
