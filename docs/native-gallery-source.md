# Original Gallery navigation and overlay qualification

This focused checkpoint executes the pinned original Gallery map prefix, complete
update handler (`2D7424`) and complete draw callback (`2D7340`). The private retail
ELF supplies its exact 60-record table at `896B70`; table data and generated game
instructions are never published.

The map includes records whose signed type at +6 is 1, or whose availability byte
at `C3F823 + index` is nonzero. The retail table has two built-in records (54 and
55), so zero unlock bytes is still a two-entry Gallery. The exact compacted map,
count, initial selection, label records and signed resource IDs are checked.
The constructor prefix stops after the style-7 list binding call. Allocation,
list construction and resource loading are explicit capture/no-op boundaries,
not claimed as actual renderer execution.

63 availability layouts cover all individual flags, none, all and a sparse set.
For each available selection the actual handler checks neutral, Left/Right
including cyclic edge wrap, L1/R1 first/last jumps, Cancel, Confirm and Square.
Additional held-repeat cases check the native >=15 and `(repeat & 5)==0` cadence
and the non-wrapping boundary behavior when no new direction edge occurs.
Resource requests must use the selected table entry, not its compact row ordinal.
All tests preserve the availability bytes. Resource requests are capture-only:
no image loading or original unlock side effects occur.

## A separate draw contract is necessary

Both visible and Square-hidden overlay paths execute the pre-overlay calls
`11399C` and `134C34`. Only visible overlay executes `11E3D4`, `2C5570` and
`142730`, and only it updates the displayed label pointer. The test verifies this
call sequence, label-write distinction, original return and stack restoration.
It does not prove GPU packet submission or actual image pixels: these calls are
capture-only boundaries. A future keyboard owner must not require a list ACK when
Square deliberately hides that list, nor grant ownership from a partially drawn
or wrong-source image. The selected resource's load/display identity needs its
own source proof before runtime admission.

The authored fixture uses actual runtime CPU/memory/MMI helpers, ASan and UBSan.
Only leak detection is disabled because the managed debugger cannot run LSan.
No live game, user saves, unlock mutations, image/audio playback or whole-game
build is involved. This checkpoint does not yet add a Gallery runtime owner.
