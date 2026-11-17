# Items modal right-click cancellation

Right-click now requests the original Cancel branch in the Items Yes/No window,
individual target picker and all-target picker. It does not move selection, call
an item effect, or write the emulated controller state.

The command belongs to an acknowledged, focused surface. The original selector
must permit cancellation. Source owner, phase, stack/return chain, item identity,
selector state, viewport and a two-frame lifetime are checked again at consumption.
Keyboard/controller input wins and revokes a queued mouse command even if the
original callback rejects that native input. Cancel uses the distinct original
11e900 read and is consumed once; a confirm read cannot consume it.

The target pickers retain their existing complete packet/finish/ACK proof in wide
mode. The Yes/No window remains 4:3-only. This does not enable Shop widescreen input
or add a global Back mapping to unrelated menus.

## Source regression coverage

With private, matching original sources and ELF supplied through `AT1_ELF` and
`AT1_SYSTEM_MENU_GENERATED`, run:

```
ASAN_OPTIONS=detect_leaks=0 python tests/test_items_confirmation_desktop.py
ASAN_OPTIONS=detect_leaks=0 python tests/test_items_target_desktop.py
ASAN_OPTIONS=detect_leaks=0 python tests/test_items_all_target_desktop.py
```

For the following tests also set `AT1_WIDE_GENERATED` to the pinned text-bound
widescreen source input:

```
ASAN_OPTIONS=detect_leaks=0 python tests/test_wide_items_target_desktop.py
ASAN_OPTIONS=detect_leaks=0 python tests/test_wide_items_all_target_desktop.py
```

The fixtures execute actual original drawing, selector and cancel consumers.
Targets execute the original 2c2498 hide handler; its child animation callback is
an explicit fixture boundary. Positive cases verify no item effect or focus
setter. Negative cases cover focus/item/viewport/expiry/cancel-permission drift,
post-staging invalidation and native-input arbitration. Wide cases additionally
refuse incomplete packet evidence, missing seal, failed ACK and aspect mismatch.
All inputs are isolated RAM; no player save is read or changed. These are CPU/source
regressions, not live-play or GPU visual acceptance.
