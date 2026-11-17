# Inventory category tabs

The exact-retail desktop-modal path now admits the eight original Items category
tabs using the original category draw chain and a bounded original selector move.
No category number or filtered inventory ID is written by the host. The source
category rebuild remains responsible for filtering and repopulating the list.

## Geometry and lifetime

- Same Items stack allocation as the list. Only settled main phase zero, depth
  one, matching callback/self identities, current category and original selector
  dimensions qualify. Tabs can be active when the selected category has no rows.
- Category object is owner+1524. Its widget uses template `421260`, initialized
  at (59,50). Eight type-25 frame records provide the actual visible bounds.
- Capture begins at `2c44cc`, follows the actual `11e3d4 -> 11e444 -> 13d02c ->
  119060 -> 1163b0 -> 116588` stack, and observes the completed type-25 packet at
  `117e68`. All eight records must be seen with exact caller/owner witnesses.
  Completion is `2c479c`, returning to the original Items draw at `2c4970`.
- Frame ACK, opacity, widget transform, source record dimensions and viewport
  identity remain required. Shared border overlap is refused rather than choosing
  an arbitrary category. No screenshot-derived or permanent screen rectangles.

## Original update path

At `2c4ad0`, after the original category getter, a tab click invokes original
selector move `11efbc`. The kernel helper checks the full instruction fingerprint,
running CPU/thread, stack, category/selector identity and at least 192 budget
units. It restores the entire CPU except charged budget and r2, the getter's
category result. The next original comparison/rebuild then sees the new category.
Unexpected partial execution is fatal, not a fake rollback of already changed RAM.

Rows and tabs share one modal owner and ACK transport, but have separate snapshots.
Row/wheel commands encountered before the original category comparison are deferred
only to the following source list-mapping seam. A category change retires the old
row map, keyboard lease and pending item confirmation. Selecting a category does
not confirm or consume an item. Native keys/controller input take precedence.

Tabs remain **4:3 only** until their own wide packet geometry is proved. Wide list
proof does not implicitly authorize tab coordinates. Use/target subdialogs are
still separate work; this checkpoint does not enable their mouse actions.

## CPU tests, not live-game acceptance

With `AT1_ELF` and `AT1_SYSTEM_MENU_GENERATED` set to private exact-retail inputs,
and `AT1_WIDE_GENERATED` set to the pinned text-instrumented composition sources
(`PYTHONPATH=tools` for the combined desktop test):

- `tests/test_items_categories.py`: actual original draw wrappers, call frames,
  all eight categories/records, source hit bounds and stale identity refusal.
- `tests/test_items_category_kernel.py`: original selector, 56 full-ABI moves,
  15 non-mutating guard refusals and four fatal partial-call scenarios.
- `tests/test_items_category_desktop.py`: actual packet capture/ACK -> production
  coordinator -> original selector/getter continuation, including empty inventory
  and stale/focus/phase/depth/native-input refusal. A second actual raw-category
  plus wide-list ACK preserves a queued row click; disabled wide tab hitboxes
  do not repeatedly invalidate the independently proven wide list surface.

These run with GCC C++20 and ASan/UBSan. They do not launch the game or execute the
full inventory rebuild/item-use effects. No game data or generated retail code is
included in the repository.
