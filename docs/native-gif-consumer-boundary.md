# Source-bound scratchpad captions through the native GPU consumer

**Current release gate: `scratch_packet_contract_verified=false`.** The complete
consumer is integrated but is not active in gameplay until exact-SHA Windows
compilation passes. Existing explicit battle-caption opt-ins remain required.

This slice preserves original packet generation, resource accounting, CPU
registers/budget, DMA submission and packet-bank rotation. It replaces only the
raster operation when the original complete caption packet reaches GIF.
The old producer rollback paths remain quarantined; direct keycap submission
remains quarantined too. This is not the whole GPU/game port.

## Ownership and freshness

1. The authenticated retail `114a04` hook prepares an owned caption canvas. It
   never clears the original context count/pointer and never mutates packet/NOP
   bytes. Admission is restricted to the two original scratchpad banks at
   `70000000/70002000`, a single original 80-byte packet and the existing
   source-bound label/caller/geometry/catalog guards. Canonical RAM stays on
   the original renderer.
2. Five per-quadword scratchpad generations are captured. Fast/slow EE stores,
   DMA-to-SPR, DMA tag transfer, IPU target aliases and GS readback target aliases
   advance generations, even when the written bytes are identical. Reset/load
   invalidates the epoch. Version exhaustion permanently refuses admission.
3. Actual `dmac::deliver` seals only a matching single-packet DMA from
   `80000000/80002000`. The staged command is taken once, revisions and all
   eighty bytes checked, and an immutable owned message is created.
4. A new `kGifNative` host queue message carries the token **outside** the guest
   packet. Original bytes are unchanged. EE, VU and render queues copy the POD
   message; a bounded 64-entry registry owns the canvases. Tokens never recycle.
5. The actual GIF walker consumes only a whole matching PATH3 packet. Original
   tag accounting and parser state remain GIF-owned. The real GPU consumer
   validates the existing target/blend/depth restrictions and retires the real
   original GS register/vertex state only after successful native raster.

Unsupported sizes/addresses, modified or reused memory, missing claims, trace
modes, external GS, incompatible GPU state, incomplete streams and masked/held
PATH3 all execute the original packet. A failed claim is terminal. Metadata
reset, skipped flush and alternative flush owners are source-pinned; preemption
invalidates pending commands. A sealed immutable message is independent of
later guest writes. GS reset and save/load invalidate queued claims too.

Live EE is excluded using a monotonic **loaded-library** latch, not compiler
readiness: cached DLLs can exist even when `active()` is false. No hidden
cross-DLL copy of the scratchpad tracker can therefore authorize a claim.

## Scope and evidence

- Retail producer, `10694c` flush, `33f840` DMA helper and actual DMA delivery:
  416 cases, 52 sidecars across all 26 battle caption rows and both banks.
  CPU/RAM/SPR equality, original resource counts and bank/pointer/count effects
  are checked. The catalog and ELF are private test inputs, not repository data.
- Scratchpad writer oracle: 118,772 ASan/UBSan checks, including actual fast/slow
  store bodies, identical-write ABA, all byte ranges and generation overflow.
- Actual GIF walker: 5,248 cases and 15,745 checks, all stream splits, tag-bit
  mutations, missing/refused callbacks and non-PATH3 paths.
- Transport and lifecycle: 1,295 ASan/UBSan checks / 225 cases across direct,
  EE-to-render and EE-to-VU-to-render routes. Masking, reset, unsupported batch
  replay, scanner parity, caps and failures fall back correctly. Queue routing
  uses controlled owned-byte copies, not real OS threads. Removing the EE
  pre-VU scanner fails the negative control.
- Actual native consumer and GS retirement: 15,390 checks including 1,024
  randomized full GS states. Raster acceptance is a controlled boundary here.
- Actual production WGSL offscreen readback: 2,496 cases using the 52 captured
  producer/DMA canvases, scales 1–6, CT24/32, clipping and dense/sparse transport.
  Zero pixel mismatches or API errors on Mesa llvmpipe OpenGL. Positions are
  normalized to (10,20) only in that offscreen loader; this is not visual
  gameplay acceptance. Existing standard and keycap GPU regressions pass.

The integration must additionally pass transport/reset ordering tests and a
whole-runtime compile before its new scratchpad gate is enabled. Windows CI and
an actual battle/menu run remain separate acceptance stages. No claim of full
native graphics or flawless gameplay follows from these focused tests.

AOT archives compiled against the old memory header must be rebuilt. The existing
compile-time header-closure binding rejects reusing those archives, including
partial-cache patching. This is necessary for scratchpad generations to cover
the generated CPU stores.
