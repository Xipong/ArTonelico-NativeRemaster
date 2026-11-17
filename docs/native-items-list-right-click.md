# Items list right-click exit

Right-click exits an acknowledged, nonempty Items list through the original
Cancel selector and stage result. It does not focus a row, invoke the item-use
branch, change inventory, or write a global controller word.

Cancellation keeps the original cancellation-enable flag. The command is scoped
to the Items main phase, the same inventory/category/layout/selection, the exact
source stack and return chain, focus, viewport and a two-frame lifetime. Native
keyboard/controller input wins, including a rejected confirm which returns before
the cancel read. A category-selector callback cannot steal the list's command.

Wide mode requires the existing completed row-packet evidence and successful
presentation ACK; it gains no new geometry exemption. Empty lists remain outside
this pointer surface's admission. Their source keyboard/controller path remains
available; this checkpoint does not claim mouse exit for empty categories.

## CPU/source regression

Provide the private pinned ELF through `AT1_ELF` and original AOT through
`AT1_SYSTEM_MENU_GENERATED`, then run:

```
ASAN_OPTIONS=detect_leaks=0 python tests/test_items_list_cancel.py
```

This executes original list drawing and selector, `142294`, `14302c` (widget
deactivation), `31add8`, `2c48ec` (stored input result) and the `2c4efc` stage exit
branch. The independent category/preview animation callbacks are fixture
boundaries. Item-use branches throw if unexpectedly reached. It covers both list
formats, scroll states, stale state/ACK/focus/viewport, and native-input priority.

With `AT1_WIDE_GENERATED` set to matching text-bound composition input:

```
PYTHONPATH=tools AT1_SYSTEM_MENU_SANITIZE=1 ASAN_OPTIONS=detect_leaks=0 python tests/test_wide_items_list_cancel.py
```

That suite retains original setter, wheel, ABI and ownership regressions, then
executes cancellation with actual transformed packet evidence. Missing packets,
failed ACK, wrong aspect and changed viewport cannot authorize cancellation.
No original game assets or generated code are committed. These isolated RAM/source
checks do not constitute live-game or GPU visual acceptance.
