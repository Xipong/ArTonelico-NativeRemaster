# Items single-actor mouse selection

The original single-actor item-use screen now has a separate source-owned mouse
surface. It is not a click-through extension of the inventory behind it.

- The original `328518` allocation is admitted only from Items' `2c4f80` return,
  with the exact parent allocation, callbacks and selected item identity.
- Only stage 0, depth 1, mode-0 eight-card layout is eligible. All-target stage 1,
  nested effect/error stage 2 and other callers retain native controls and block
  hidden-parent mouse interaction.
- Card bounds come from completed original type-14 frame parameters at `11715c`,
  after the original fill and frame producers. Both the descriptor and complete
  card/loop/grid call chain are authenticated. This is a bounded CPU source
  proof, not a claim of visual or GPU validation.
- A successfully presented, recent matching viewport snapshot is required.
  Wide pointer admission additionally requires the completed-card packet witness
  described in [the widescreen target adapter](native-items-target-wide.md).
- A click invokes original `11efbc` to focus the original 2D selector. The
  original selector then receives one scoped confirm operand, and the original
  `328050` actor mapping and item-effect consumer continue. No global pad word,
  selected actor ID, inventory count, HP or effect result is manufactured.
- Row-major selector ordinals and column-major card storage are explicitly
  converted. Disabled, missing and transparent actors cannot be activated;
  the two-pixel overlapping frame boundary is conservatively refused.
- Native input wins. Owner/phase/depth/item/actor/layout/focus/viewport drift,
  failed presentation, expiration and retirement invalidate staged clicks.
  Partial checked-setter execution is fatal, as for other native adapters.

## Targeted verification

With the exact private retail ELF and raw generated units:

```
AT1_ELF=/private/boot.elf
AT1_SYSTEM_MENU_GENERATED=/private/raw
ASAN_OPTIONS=detect_leaks=0
CXX='g++ -mavx2'
python tests/test_items_target.py
python tests/test_items_target_kernel.py
python tests/test_items_target_desktop.py
python tests/test_items_target_instrumentation.py
```

The source fixture executes original type-14 producer and actor mapping code,
with explicit recording boundaries for GS submission and final item effects.
The kernel fixture checks all 64 source/target pairs, full CPU ABI preservation,
14 refusal cases and four fatal partial-execution cases. The desktop fixture
executes original selector and stage-0 consumer after source capture and ACK,
including pre-staging and post-focus invalidations. These tests do not run the
full game, assert game asset quality, or replace later in-game validation.

The recipe instrumentation stage inserts seven exact target hooks. The following
menu-keyboard stage reconstructs and replays the complete target predecessor
before accepting the original unit hash. Modified units and duplicate hooks are
rejected. Original keyboard/controller handlers remain in place.
