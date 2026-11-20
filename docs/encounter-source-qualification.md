# Encounter HUD producer boundary

The first complete candidate is the field encounter indicator, not a battle
party panel. Its existing authenticated retail owner draws one backing sprite,
one optional fill sprite, and one frame, in that order. The private retail
parity fixture checks the original and native data preparation against the
same real packet writer; the zero-width fill does not produce a draw.

The new candidate captures the whole prepared family at the original
`1CAE50 → 119060` list-call seam. It reads the real fill amount, source
descriptors, sprite records and placement after preparation. It returns copy
owned values as one unit, never relies on coordinates for ownership, and
refuses without changing the output if any role or source invariant drifts.
The pinned AOT source now invokes capture just before its original call, after
native data preparation. The source route binds the saved family to its
caller stack, frame, reset epoch, and exact live records, then admits its
computed XY only when it reproduces the same original XYZ endpoint. The
legacy render-stage option to expose qualified failures remains unchanged.

## Native type-0 descriptor layout

The exact encounter owner also prepares the type-0 sprite ordinal and fixed-point
placement natively at `118B58..118B88`. The code accepts only immutable
source-bound records that still match live bytes and the saved list/stack/frame
owners. The original call instruction and delay slot still execute with the same
registers and guest budget. Retail AOT tests match immediate pre-call CPU images
and final output for 604 authenticated layouts. Source drift falls back without
changing any guest state. No texture residency or scheduler code is skipped.

## Native type-0 packet emission

For the proved three encounter sprite roles, the native producer replaces the
non-yielding type-0 tail at `114914..114A04`. It emits the exact existing GIF
record and then continues at the same guest epilogue. Original texture/CLUT
setup, queue reservation, capacity checks and any flush/yield still execute
before the tail. A mismatch in scope, guest code, source data, dimensions or
memory ranges, or active guest memory watches leave the original writer in charge. This does not disable
DMA or combine every sprite into one atomically admitted GPU submission.

The exact retail AOT differential exercised 604 native tails across all 101
fill amounts and two hue/animation paths. It compared against the real
generated fallback, including all packet bytes, retained padding, final guest
ABI and budget, plus paused draw/material boundaries. A changed instruction
refuses the native tail before any write. Three additional scratchpad sprites
matched every written lane revision, unmodified padding and all six sealed
XYZ endpoint claims. This is a CPU/component proof, not a
windowed game or performance result.

The remaining P1 work is to resolve atlas/palette and render-owner acceptance
before taking over the complete list call. Keep material, queue and side
effects on their original path until an equivalent owner is proved.

The same bound encounter renderer now resolves the original type-0 descriptor
tint before dispatch. This replaces `11660C..116668` with native RGB packing
and signed alpha scaling, including the stock zero-tint branch, RGBAQ write,
HI/LO and budget. The resume label still enters the original descriptor
dispatch and any texture, CLUT, or DMA work; the per-entry list scheduler
and its yield points remain untouched. The private differential compares
the complete CPU image and RGBAQ right at the retained dispatch boundary.

## Reproduce the local component check

Run `python -m pytest -q tests/test_encounter_source.py`. The instrumented
C++ fixture feeds all 101 fill percentages through the real native data
preparation and checks 14 rejection cases under ASan/UBSan. It asserts exact
source ownership/copy semantics and no CPU/RAM/scratch mutation on capture.
The private differential fixture `tests/test_encounter_gauge_widescreen.py`
also checks both sides of the producer boundary when the pinned ELF/AOT is
provided. Neither fixture is a windowed acceptance test.

## Show native refusal in the Windows PLAYER

Add `--qa-native-encounter-only` to an isolated gameplay run. If the
native compositor refuses a verified textured encounter sprite after
geometry/state admission, the sprite is missing rather than silently
drawn by GS. Check `matched_prepared_vertices` and `native_packet_tails`
for source activity, and `encounter_qa_hidden` for visible refusals. This is
a per-sprite count, not whole-widget acceptance. Zero does not prove
ownership: an unverified packet, stale geometry, or a run with no
encounter sprites does not increment it. Other HUD families, normal
launches without the flag, and guest packet/state processing are unchanged.
