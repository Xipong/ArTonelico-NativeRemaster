# HSE hook layers and modification boundary

This refactor separates the existing owner-layout decoder from the lifecycle
hook state machine. It adds no feature flag, writer observation, timing change,
render route or activation path.

## Data adapter: `at1_hse_owner_layout.hpp`

- `Layout` names the pinned owner field offsets and sizes in one place.
- `MemoryView` is a borrowed read-only span with the same checked-copy/zero-on-
  invalid-read semantics as the previous hook helpers. It does not retain or
  own guest allocations.
- `Inputs` aliases the existing canonically named value snapshot, including raw position/transform
  bit patterns. There is no float conversion, scale policy or animation update.
- `read_inputs` preserves decoder order, flag checks, bounds and unchanged output
  on refusal. `read_output` is used only after the existing owner bounds check.

The adapter depends on neither CPU registers nor lifecycle globals. A future
layout migration can be reviewed and tested independently instead of mixing it
with reset/draw/receipt transitions. Offsets remain revision-specific, not a
universal game-object schema.

## Source bridge: `at1_hse_owner_hooks.hpp`

Existing `configure`, `reset_begin/complete`, `draw_begin/admit/complete/abort`
and `take` signatures remain unchanged. The bridge still owns CPU/stack/return-
address checks, pinned source verification, reentrancy refusal, ledger tickets,
retained receipt state and one-shot delivery. The canonical `ps2::at1_hse_owner_hooks::Inputs` type identity remains unchanged; its
`range`, `read` and `inputs` helpers delegate to the data adapter.

## Remaining boundaries

`at1_hse_owner_epoch.hpp` owns generation bookkeeping, not RAM decoding.
`at1_hse_dma_hooks.hpp` owns append/flush/submission provenance and copied batch
handoff, not the actor's simulation. The pure ordered-replay helper consumes
immutable submissions; it is not a live renderer or scene-owner selector.

The native header delivery inventories include the new dependency for profile
binding, Windows staging and source-package validation. No generated game code
or original assets are added.

## Equivalence checks

A frozen pre-refactor decoder is compared against the extracted adapter for
valid layouts, source flags, resource/transform pointers, exact bounds, null
memory, raw bit patterns, unchanged failure outputs and 10,000 deterministic
mutations. The original source hook fixture checks the existing disabled/enabled
lifecycle and complete emitted GIF bytes. These checks demonstrate preserved
behavior for the covered contract; they do not establish full-game acceptance
or live interpolation permission.
