# Resource and caption composition repair

This integrates the applicable source-transform fixes from PR #2 without
replacing current native modules or their delivery inventories. The DDS codec
split, centralized input profiles, and Rodin/UTF-8 receipt dependencies remain.

The Recipe selector/row inverse reconstructs the exact reviewed predecessor
and requires a byte-identical forward replay. Battle ring operands are reversed
before the UI selector validates that predecessor. Name-text validation accepts
the same complete Recipe/Items row chain. Missing or modified callbacks and
foreign complete-unit edits remain refusals.

The sprite capture repair belongs in `instrument_scene_units.py`, where that
function now lives, rather than restoring the older resource instrumenter.
Caption packet validation normalizes only the known wide/UI producers for its
pinned validation body; emitted hooks and XYZ stores are not replaced. Caption
flush validation reverses the exact current HSE DMA producer for validation,
retaining HSE callbacks and all five existing caption lifetime discards.

`test_pr2_resource_composition.py` uses private original AOT input supplied by
`AT1_COMPOSITION_RAW` and the original ELF via `AT1_ELF`. It exercises production
subtransforms, full pinned predecessor/replay checks, and foreign-edit refusal.
The text stage runs its actual file/ELF binding before the wide/row/packet chain.
The initial desktop selector adapter is constructed from the production operand
constants and authenticated by the complete-unit inverse/replay contract.

These tests are not a fresh whole-translator/13-stage pipeline, native build,
GPU rendering test, or live-game acceptance. PR #2's Windows startup results
belong to its historical tree and are not claimed for this integrated tree.
No original game bytes or generated AOT files are distributed with this change.
