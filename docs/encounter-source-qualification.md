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
The original list call and its packet writes still execute; this is not a
producer skip, a frame-time claim, or visual acceptance.

The next step is to use the pinned JAL and complete AOT source to prove exact
live-out and rendering side effects. The list call can change texture/CLUT
state, scratch context and queue order, including across a yield. A producer
hook must not skip those operations just because source capture succeeded.
Resolve the exact atlas and palette before accepting the complete native widget
at the render boundary. Keep the original path when that cannot be proved;
only then remove an exact, equivalent packet-writing scope and verify the real
PLAYER against the original visual, side effects, and reset/load behavior.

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
drawn by GS. Look for `encounter_qa_hidden` in the launch log. This is
a per-sprite count, not whole-widget acceptance. Zero does not prove
ownership: an unverified packet, stale geometry, or a run with no
encounter sprites does not increment it. Other HUD families, normal
launches without the flag, and guest packet/state processing are unchanged.
