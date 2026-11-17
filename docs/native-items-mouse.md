# Source-bound inventory mouse

The exact SLPS-25604 desktop-modal build now routes acknowledged inventory row
clicks through the original generic-list focus setter and original Items ID
consumer. It does not write inventory IDs or the global pad word.

## Source boundary

- Items owner: stack allocation at `2c5408`, 29,472 bytes. Ready after callback
  registration `2c54a4`; retire at `2c54bc` before stack restoration.
- Only settled category 0..7, native main phase 0, depth 1, matching callback
  table/self pointer can own the surface. A nested target/use dialog blocks the
  hidden parent. Returning requires a fresh rendered-frame ACK.
- Container owner+2688, generic list owner+2704, filtered ID array owner+23104.
  Actual post-offset type-25 row geometry and original 3/4 list templates are
  captured through existing generic-list draw seams. No text bounding-box guess.
- Original mapping `2c4ca8` consumes r15 ordinal and updates cached Item ID.
  Checked kernel helper calls original `142f00`/`11f31c`, charges its budget,
  restores full CPU ABI, refreshes r15, and leaves mapping to original code.
- Generic selector runs before mapping in the native framework. A coordinate
  confirm can survive until the next matching selector evaluation, at most two
  frames, with owner/stack/cached-ID checks. It is consumed once at `11e870`.
- Failed presentation, stale geometry, source/viewport changes, native keys or
  controller input, category transition and retirement refuse pointer dispatch.

Initial scope is visible eligible Items rows in **4:3**. Wide inventory geometry
remains closed pending scoped rendering proof. Wheel navigation over these rows moves one adjacent enabled item without
wrapping or confirming, using the original setter/clamp to update scroll/cache.
Old geometry is retired until a new ACK. Category tabs are now separately
source-bound, including empty inventory; see native-items-categories.md. Target
selection and item-use effects are not claimed as mouse-enabled by these changes.
Keyboard/controller paths remain native. Full live-game/GPU validation remains
outstanding; this checkpoint is not a complete PC-remaster declaration.

## Targeted tests

Use private exact-retail ELF/AOT only (not committed):

```
AT1_ELF=/path/boot.elf AT1_SYSTEM_MENU_GENERATED=/path/raw \
AT1_SYSTEM_MENU_SANITIZE=1 ASAN_OPTIONS=detect_leaks=0 \
CXX='g++ -mavx2' python tests/test_native_items_pointer.py
AT1_ELF=/path/boot.elf AT1_SYSTEM_MENU_GENERATED=/path/raw \
AT1_SYSTEM_MENU_SANITIZE=1 ASAN_OPTIONS=detect_leaks=0 \
CXX='g++ -mavx2' python tests/test_items_desktop_pointer.py
```

Pure bridge test executes pinned original draw, focus/clamp, ID mapping and
selector instructions. Production integration test includes the real kernel
setter and coordinator, with controlled clock, renderer ACK and scheduler
endpoints. It covers 100 setter ABI/budget cases, 23 pre-mutation refusals,
4 fatal partial-call paths, both list modes/scrolled positions, ten stale or
foreign input refusals and ownership reacquisition after a nested dialog.
It does not execute item consumption or launch the game.

Wheel integration additionally covers both list modes, upward/downward crossing of
the visible-row boundary, list endpoints and stale geometry after scroll.

The Items category selector executes before the list selector in each main
update. It cannot consume the list's delayed pointer confirmation: the pending
pulse is retired only at the exact list selector identity (G+58, RA `1422b0`,
stack owner-128), or by cancellation/native input. The regression exercises this
category-then-list ordering.

Completed source list frames also admit the existing keyboard navigation policy
in wide/aspect-fallback presentation. That admission is separate from mouse
geometry and is revoked on a nested phase, source retirement or environment
change. It does not authorize wide inventory coordinates or child-dialog keys.
