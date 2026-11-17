# Dormant HSE source-kind observation at the PATH3 producer

The original-source instrumenter now composes three additional scopes after the existing HSE owner hooks:

- The original simple-sprite append at `0x126790` and common completion at `0x126EA0` stage bounded 112-byte copies. The rotated path rejects this narrow scope without changing the game's renderer.
- The original `0x10694C..0x106A0C` packet flush opens and closes an authenticated HSE PATH3 scope, checking its display, stack and return identity. A generic DMA send alone cannot open that scope.
- Successful enclosing-wrapper completion confirms the staged epoch/owner/draw-sequence identity. Failed/incomplete scopes, reset, new wrapper entry, source-code drift and stale lifetime cancel staging.

`dmac::deliver(ch2)` observes the immutable payload before the existing native-packet/scene/GIF route. Its new call is explicitly guarded by the dormant adapter's active flag. It passes the actual channel's normal-send mode and live-library state; chain mode and loaded guest libraries reject the batch. There is no PATH1 model token, queue marker, mutable owner lookup on a render thread, route replacement or GPU dispatch. Palette/foreign transfers outside the pinned flush scope cannot acquire this source kind.

The adapter confirms from a successful owner-hook receipt, but does not expose a batch until all 13 copied sprites have been submitted and the current ticket still matches. Its public single-EE `take` then consumes that actual one-shot wrapper receipt and verifies its identity before returning value-owned bytes. It refuses if another consumer already took the receipt. Late buffered submissions are supported after wrapper completion; a new wrapper before delivery cancels the old batch rather than guessing scene ownership.

The source tool verifies full SHA-bound original append/flush bodies and composes with authenticated owner hooks. Runtime checks additionally reject drift in the corresponding bounded ELF spans. Build receipts and packaged-header inventories include the new observer and its previously reviewed provisional helper. Default owner-hook configuration remains disabled; there is no environment/host startup activation and no production caller of the batch consumer.

## Evidence and limits

`test_native_hse_dma_hooks.py` executes the actual private owner reset, wrapper, HSE draw and original PATH3 submission routines with the composed hooks. The MMIO fixture invokes the exact observer statement extracted from production `dmac.cpp`, including its normal-mode and live-library guards. Disabled and enabled runs preserve complete GIF bytes at X=320/321/322. The 13 returned copies match a separate GIF parser. Controlled chain/live-library negatives preserve ordinary source output but deny native batch delivery. `test_hse_dma_instrumentation.py` checks full-source/ELF bindings, reversible composition and delivery inventory. The edited production DMAC translation unit also passes a targeted Linux GCC syntax-only compile.

This does not run the complete production DMA scheduler or asynchronous queue in the source fixture: hardware completion and sync services remain controlled as in the preceding PATH3 test. It does not establish full-scene ordering, resource allocation lifetime, camera ownership, render-thread handoff or live interpolation. No simulation speed, save, graphics default or normal GIF routing behavior is intentionally changed. Any future replay must separately prove those missing boundaries. Private generated code, assets, packets and images are not published.
