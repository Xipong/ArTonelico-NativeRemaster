# Observed DMA RAM writes: isolated source witness

`test_hse_dma_write_revisions.py` extracts the current production `vu_window`,
`target`, `ipu_push`, and `ipu_push_many` functions. It adds **test-only** revision
taps beside the existing world-registry notifications at the resolved RAM target
and the IPU fast bulk bypass. No production DMA function or routing is changed.

DMA address bit 31 means scratchpad, unlike an EE cached RAM alias. Feeding raw
DMA addresses into the EE normalizer would wrongly invalidate RAM for SPR writes.
The test observes only the already-resolved RAM address, preserving the actual
VU/Scratchpad selection, qword alignment and RAM wrapping. It checks both bulk
and per-qword paths, partial channel completion, disabled/empty transfers, alias
and end-of-RAM fallback, and unchanged transfer bytes/channel accounting with
observation off/on. VU waiting, completion and watch logging are controlled stubs;
this is not a full hardware/worker scheduler test.

`target` is also reached by production SPR-to-RAM and GS image readback paths,
but those complete paths are **not executed by this witness**. In particular,
GS readback's contiguous-run discovery calls `target` speculatively, so a future
tap at that shared accessor can conservatively invalidate before a real write.
That is safe refusal, not exact write-count evidence.

SIF/CDVD, native memset/LZR/resource decode, direct pointer writes and loaded EE
libraries remain unobserved. A deliberate raw `memcpy` counterexample still
leaves the ledger unchanged. The previous EE test and this DMA test together do
not establish complete writer coverage, exclusive packet-buffer ownership or
live interpolation permission. No assets, packet captures or generated game
code are included.
