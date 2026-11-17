# Presented widescreen actor-target mouse surface

This extends the single-actor Items target adapter after the complete mode-0
card composition. The viewport inverse uses the same original final-X affine
map, rather than guessing rectangles from a stretched framebuffer.

A target pointer surface is admitted only when all of the following agree:

1. Original target owner, item ID, phase/depth, actor IDs and card layout.
2. The actual transformed frame packets: eight nine-patch border pieces and
   the original type-14 shadow/fill, two XYZ endpoints each. The signed atlas
   shadow offsets are respected, including the original inset rather than an
   assumed positive shadow margin.
3. Completion of each visible card's original draw at `2c1014`, after the whole
   descriptor list. The complete fourteen-record type layout, original mode,
   visible actor and card/loop/grid callers are checked again at that boundary.
4. Completion of the same grid, with exactly the visible-card mask and no
   duplicate, partial or reused per-card witness.
5. An immutable submitted snapshot, successful matching presentation ACK,
   actual viewport aspect and current focus/viewport revision.

The checked original 2D focus setter, one-shot original selector operand, actor
mapping and item-effect consumer are unchanged. Missing old-generation producer
hooks, a missing card-completion hook, a movie/inactive compositor, mixed aspect,
failed presentation or stale identity keeps the pointer closed. All-target stage 1 uses a separate no-focus-change confirmation path, described
in `native-items-all-target.md`. The original animation-wait stage stays closed.

## Bounded tests, not a live-game claim

`test_party_frame_witness.py` executes original transformed type-14 frame/shadow
producers, verifies the actual eighteen endpoints and refusal of incomplete,
changed-mode/type, unrelated-call and wrong-card seals.

`test_wide_items_target_desktop.py` executes the original type-14 producers and
list traversal, then the production coordinator/presentation protocol, checked
focus setter, original selector and original actor consumer. Other card component
renderers and the final effect service are explicit boundaries in this combined
fixture. Their full renderer arithmetic is covered separately by the panel,
number and bar fixtures; no synthetic glyph-count proof is substituted.

Tests cover every target card, an identical second ACK preserving a queued
click, missing fill/card completion, failed ACK, actual-aspect mismatch, stale
viewport and inactive composition. They require the pinned raw AOT plus the
pinned text-stage wide composition input, including unit 0003. They do not prove
texture residency, GPU/Windows output, live game timing or final visual quality.

