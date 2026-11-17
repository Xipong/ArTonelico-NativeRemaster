# Source-bound scratchpad captions through the native GPU consumer

**Current release gate: `scratch_packet_contract_verified=true`, opt-in only.**
The integrated owner-lifecycle consumer passed Windows runtime/launcher build and
tests in CI #9 at `679ef9249c8c64a80bc0622f71d7b65662b5c35f`.
Enable a category explicitly with `PS2_AT1_NATIVE_BATTLE_NAMES=1` and/or
`PS2_AT1_NATIVE_BATTLE_COMMANDS=1`, plus the valid explicit
`PS2_AT1_NATIVE_LABELS` catalog. Absent/other values keep original sprites.
The old `draw_contract_verified` and `packet_contract_verified` remain false.
This is build/contract acceptance, **not live gameplay acceptance**.

This slice preserves original packet generation, resource accounting, CPU
registers/budget, DMA submission and packet-bank rotation. It replaces only the
raster operation when the original complete caption packet reaches GIF.
The old producer rollback paths remain quarantined; direct keycap submission
remains quarantined too. This is not the whole GPU/game port.

## Ownership and freshness

1. The authenticated retail `114a04` hook prepares an owned caption canvas. It
   never clears the original context count/pointer and never mutates packet/NOP
   bytes. Admission is restricted to the two original scratchpad banks at
   `70000000/70002000`, an aligned original 80-byte packet within that bank and the existing
   source-bound label/caller/geometry/catalog guards. Canonical RAM stays on
   the original renderer.
2. Five per-quadword scratchpad generations are captured. Fast/slow EE stores,
   DMA-to-SPR, DMA tag transfer, IPU target aliases and GS readback target aliases
   advance generations, even when the written bytes are identical. Reset/load
   invalidates the epoch. Version exhaustion permanently refuses admission.
3. Actual `dmac::deliver` seals a canonical bank DMA of 5–512 quadwords from
   `80000000/80002000`. Each selected packet must lie wholly within that batch.
   Up to 64 staged commands are taken once, their revisions and eighty bytes checked,
   then the **entire original batch** is copied into one immutable owned message.
   Prefix/suffix bytes and their ordering are preserved; no extra flush or queue
   split is introduced.
4. A new `kGifNative` host queue message carries the token **outside** the guest
   packet. Original bytes are unchanged. EE, VU and render queues copy the POD
   message, including sorted non-overlapping packet offsets; a bounded 64-entry registry
   owns the canvases. Tokens never recycle. The 9,224-byte POD fits both queue
   rings and contains no borrowed pointers.
5. The actual GIF walker consumes only a whole matching PATH3 packet **at the
   selected offsets**. An earlier identical tag cannot steal a token, and an
   offset inside predecessor payload is not a tag boundary. Original
   tag accounting and parser state remain GIF-owned. The real GPU consumer
   validates the existing target/blend/depth restrictions and retires the real
   original GS register/vertex state only after successful native raster.

The existing PATH3 hold owner runs the original `packet_length` accounting over
all batch bytes before output, including an incomplete final tag. EE signal
scanning, VU ownership, masked release and render parsing retain their original
roles. A batch is not split into independently scheduled native/guest pieces.

Unsupported sizes/addresses, modified or reused memory, missing claims, trace
modes, external GS, incompatible GPU state, incomplete streams and masked/held
PATH3 all execute the original packet. A failed claim is terminal. Metadata
reset, skipped flush and alternative flush owners are source-pinned. The real
alternate flush keeps pending work through DMA, then clears it at its shared
post-delivery/skip join `106a90`; clearing at entry would prevent natural batches
from ever reaching the consumer. Preemption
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

Transport/reset ordering contracts and whole-runtime Windows compilation have
passed. An actual battle/menu run remains a separate acceptance stage. No claim of full
native graphics or flawless gameplay follows from these focused tests.

AOT archives compiled against the old memory header must be rebuilt. The existing
compile-time header-closure binding rejects reusing those archives, including
partial-cache patching. This is necessary for scratchpad generations to cover
the generated CPU stores.

## Required live acceptance before recommending the opt-in

Use a freshly rebuilt static AOT archive and the matching caption catalog, not
an old cached archive. Record commit SHA, GPU/backend, resolution and UI scale.
Keep a baseline run with both battle flags unset, then cold-boot the identical
save with names only, commands only, and both enabled (flags are process-cached).

- Compare the same battle party/command selection: baseline geometry and HP bars
  must stay unchanged; names/commands must be legible, correctly centered and
  clipped, with no missing/double sprites or stale labels after selection.
- Exercise transitions into/out of battle, command submenu changes, repeated
  opening/closing and at least two consecutive battles. Test 1x and higher UI
  scales, then widescreen separately. Capture paired stills/video, not only logs.
- Save/load and reset while captions are visible; ensure no old caption survives
  and newly prepared captions resume. Repeat with threaded VU/render enabled.
- Verify default flags and a missing/invalid catalog retain original rendering;
  do not treat fallback-only screenshots as proof of native drawing. Confirm
  native acceptance via the consumer's accepted-draw counter in a diagnostic
  build/debugger, without enabling a GIF trace mode (which forces fallback).
- Check frame pacing and compare non-caption scene pixels. Any ghosting, ordering
  difference, crash or stale text blocks recommendation; keep the flags unset
  while investigating. No automatic user-mode enablement is part of this gate.

## Multi-claim accumulated battle captions

Each bank retains up to 64 independently revision-bound caption preparations.
A new preparation at the same offset replaces only that preparation; stale
revisions are pruned. Seal takes all pending work once, validates each packet,
sorts accepted claims by offset, and copies the complete original DMA batch.
The GIF walker evaluates each claim at its actual tag boundary. One stale,
refused or overwritten caption cannot discard the other valid captions.

The global queue cap remains 64 canvases: under backpressure, excess claims use
the untouched original draw rather than lose output. Token exhaustion similarly
fails closed. No pending/queued host metadata is serialized into save states.

Evidence:
- Actual retail producer/flush/DMA oracle: 1,250 cases / 520 accepted claims,
  including all 26 supported name/command source rows accumulated into one
  130-quadword batch in each bank. CPU/RAM/SPR match the original sequence. The
  caller state is source-bound fixture state, not an executed battle scene.
- Transport: 3,156 ASan/UBSan checks / 459 cases, including 3/26/64 claims in one
  indivisible queue message, reverse staging, isolated stale claims, same-byte
  packets at other offsets, complete Held/scanner state, and truncated suffix
  masking/continuation/release. Dropping original hold accounting fails the
  negative control.
- Actual GS consumer/retirement: 26,654 checks over 1,024 randomized states,
  including three native replacements within one uninterrupted GIF walk. Each
  GPU call sees the exact original predecessor state; final GS state/counters
  match original rendering. GPU acceptance is controlled in this CPU oracle.
- Registry: 781 ASan/UBSan checks, capacity, sorting, overlap, bounds, both banks,
  ABA/pruning/replacement, isolated identity refusal, replay and token exhaustion.
- Actual alternate flush: 48 ASan/UBSan cases with identical CPU/RAM/helper
  traces; its DMA helper and pending registry are controlled boundaries,
  separate from the actual-registry transport tests.

This removes the former latest-only selection: **multiple battle names and
commands can be native within one accumulated batch**. Runtime admission may
still refuse incompatible GS state or resource bindings. Ordinary menu titles
remain deliberately excluded pending their complete caller-through-flush
integration. No actual game screenshot or Windows playthrough is claimed here.

## First caption after an atlas change

The native bridge no longer requires the *previous* context TEX0 to equal the
caption packet's TEX0. That unnecessarily left the first caption on the original
font after an atlas switch, while later captions could become native.

This is not a relaxation of palette ownership: a caption tail still requires
CLD=0. The native canvas never samples the old texture or CLUT; the exact original
TEX0 write retires after successful raster, with no palette load or CBP latch
change for CLD0. It still invalidates the normal setup generation. Nonzero tail
CLD, incompatible blend/depth/target storage, trace and external paths refuse as
before. A previous TEX0 with nonzero CLD does not repeat its old palette load.

The actual bridge/GIF/GS oracle now passes 28,701 checks. Added cases cover 128
previous atlas/CLD combinations, the first native caption and a subsequent
ordinary textured sprite: full GS state, register/primitive counters and setup
generation match the original sequence, with no palette reads. Reinstating the
old equality guard fails this test at runtime (check 26,651). Raster acceptance
remains controlled in this CPU test; this does not claim a live battle capture.
