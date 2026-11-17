# Packet-proven wide Items / Recipe list pointer

Generic list clicks use the same centered 4:3-safe UI composition as their
actual cap/fill/cap packets: normalized viewport left 8192, width 49152,
height 65536. Native row ordinals, item/recipe IDs, original setter, scrolling,
and native confirmation remain owned by the game's original code.

Requested wide mode is **not** permission to use those coordinates. A new
EE-only witness records the last two actual emitted XYZ endpoints for each of
the nine admitted highlight resources (108 bytes, fixed storage, no allocation).
A proven list begin clears it. Post-render row capture consumes it once and
requires all six endpoints to equal the transformed source primitive's exact
three rectangles. Partial, duplicate, mismatched, older-frame, and movie/mixed
witnesses fail closed. A new frame clears all prior endpoints. Old generated
units never call the new producer and therefore cannot unlock wide clicks.

The captured proof bit travels with the immutable submitted frame, not mutable
latest-render state. Successful presentation and the existing actual-GS-aspect
match are still required. Missing geometry proof suppresses pointer publication
without suppressing an otherwise authenticated source keyboard lease.

## Executed validation

- `test_wide_list_packets.py` executes the pinned original `123bd8` strip
  renderer and `1147e8`/`114ccc` cap/fill producers. Across 48 rows/styles/origins,
  every packet word is compared; only packed XYZ X changes. Admitted settled
  flags 5 take the stretched branch and do not issue a local scissor change.
  It also checks partial/repeated/overlapping rows, epoch changes and movie tags.
- `test_wide_items_desktop_pointer.py` and `test_wide_recipe_desktop_pointer.py`
  join those real packet producers to original list draw/capture, production
  coordinator submit/ACK, bounded original kernel setter, ID mapping and
  original selector confirmation. Both layout modes and nonzero scroll run.
  Missing producers, failed ACK, wrong actual aspect and stale viewport refuse.
  Existing lifecycle and 4:3 scenarios remain in the fixtures.

Set `AT1_ELF`, `AT1_SYSTEM_MENU_GENERATED` to the pinned raw AOT, and
`AT1_WIDE_GENERATED` to pinned text-instrumented AOT for combined tests.
`AT1_SYSTEM_MENU_GENERATED` is the text-instrumented directory for the standalone
packet test. Use an existing C++20 compiler via `CXX` (validated with Clang 19).
No retail bytes or generated AOT are published. Texture residency/state and
scheduler endpoints are controlled in these CPU fixtures: this is not GPU
raster output, full-game visual QA, or a Steam Deck/FPS claim.

Category tabs and other wide submenus are separate surfaces, not implicitly
admitted by this list proof. Settled-list source bounds and transition guards
remain unchanged.
