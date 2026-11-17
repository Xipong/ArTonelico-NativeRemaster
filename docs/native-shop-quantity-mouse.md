# Source-owned Shop quantity arrows and wheel

This checkpoint adds mouse adjustment of the original Shop quantity control in
buy phase 6 and sell phase 13. It does **not** implement mouse acceptance of the
subsequent confirmation menu, nor execute purchase/sale transactions in tests.
Keyboard and gamepad retain the original confirm/cancel behavior.

## Runtime

- The existing Shop framework ledger supplies owner, stack, generation, scope,
  phase and Shop ID. Hidden parents and unrecognized nested windows cannot
  borrow the quantity surface.
- Original draw `30944c` must belong to `owner+73360`, return to `2dbce0`, render
  the exact type-11 highlight `4284c0`, and finish at `309578`. The snapshot is
  immutable through submission and successful presentation ACK.
- Original template `428490` supplies the highlight and two arrow records. The
  arrows' atlas `412454` is 15 by 22 pixels, with zero offsets: relative bounds
  `[13,28) x [18,40)` and `[87,102) x [18,40)`. Clicks outside these arrows do
  not accept or adjust anything. Wheel adjustment is limited to the numeric
  highlight, not the whole window.
- Fixed geometry is admitted only at original scale 1, zero rotation, full
  opacity, unchanged widget position and valid source template. Widescreen
  pointer remains closed pending full surrounding Shop rendering proof.
- Arrow clicks and wheel movement contribute only a local pressed operand to
  the exact original numeric consumer `11f7e4` called by `309400`. They never
  rewrite global pad state or quantity RAM. Original numeric routines retain
  their clamp, acceleration, feedback, cache and stage semantics.
- Six numeric pressed reads are scoped to one source evaluation. Exact stack
  witnesses identify the Shop callback. The return seam clears the operand,
  queued clicks are discarded after adjustment, and a new ACK is required.
- Native input wins. Phase, item, mapping, available range, price, numeric
  state, viewport/focus, source ownership or presentation freshness changes
  invalidate the event.

## Verification

`tests/test_shop_quantity_desktop.py` runs original quantity draw, template loop,
actual type-11 geometry, production coordinator/ACK, original numeric control,
original increase/decrease and original buy/sell quantity consumers. It covers
both phases, min/middle/max values, wheel, replay, repeated ACK, native cancel,
and thirteen stale-state/failed-presentation cases. Inventory is checked
unchanged. No transaction initializer is selected into the harness.

Rendering of other descriptor families and settled animation service calls are
explicit test boundaries. These CPU/source fixtures are **not live gameplay,
GPU acceptance, Windows packaging or transaction coverage**.

`tests/test_shop_quantity_instrumentation.py` verifies complete-unit pins,
exactly six local numeric reads, preserved existing selector interception and
rejection of drift/repeated transformation. No game assets or generated game
functions are included in the repository; fixtures extract pinned private
sources at test time.

Run with a private original ELF and matching raw generated directory:

```sh
AT1_ELF=/private/boot.elf AT1_SYSTEM_MENU_GENERATED=/private/raw \
  ASAN_OPTIONS=detect_leaks=0 CXX='g++ -mavx2' \
  python tests/test_shop_quantity_desktop.py
AT1_ELF=/private/boot.elf AT1_SYSTEM_MENU_GENERATED=/private/raw \
  python tests/test_shop_quantity_instrumentation.py
```
