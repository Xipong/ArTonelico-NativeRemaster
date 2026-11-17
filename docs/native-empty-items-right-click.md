# Right-click exit from empty Items categories

An empty category now has a cancel-only mouse surface. It is not represented as
a fake row, and it cannot authorize an item focus setter, item confirmation or
wheel movement. Populated-row admission continues to require at least one item.

The original category strip must complete its source draw and presentation ACK.
The same immutable submission includes a separately validated zero-count list
snapshot. Wide mode requires the existing category packet proof and matching
presentation aspect. A later RAM read cannot invent a surface for an older image.
The category snapshot is revalidated before staging and before consuming Cancel.

The empty-list shape requires consistent zero counts, zero selected/scroll slots,
zero original selector item flags, the registered Items main phase, settled
visibility and the original cancellation permission. Changes to category, layout,
count, selector state, phase, focus or viewport invalidate the command. Keyboard
and controller input have priority. No global pad word is rewritten.

## Original-source checks

The zero-count initializer test executes `1427a8`, `11f3fc`, `11f420`, `11f3d0`
and the original scrollbar setup. It then executes the native selector, list
widget deactivation and Items result/exit branch. The filtered item count is a
fixture input; inventory filtering and animation timing are not claimed as tested.
Renderer-bound and category/preview animation endpoints remain explicit fixture
boundaries. Original source hashes, including unit0086, are pinned.

```
ASAN_OPTIONS=detect_leaks=0 python tests/test_items_empty_source.py
PYTHONPATH=tools AT1_SYSTEM_MENU_SANITIZE=1 ASAN_OPTIONS=detect_leaks=0 python tests/test_items_empty_cancel.py
```

Set `AT1_ELF`, `AT1_SYSTEM_MENU_GENERATED` and, for the combined desktop test,
`AT1_WIDE_GENERATED` to private matching inputs. The combined fixture runs all
8 empty categories in 4:3 and wide mode, retains category/list click regressions,
and checks pre/post-staging invalidation, failed/missing packet evidence,
failed ACK, aspect mismatch and native-input priority. It never performs item
use or modifies a user save. These are isolated CPU/source checks, not live-game
or GPU visual acceptance.
