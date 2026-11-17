# Source-owned Shop Yes/No mouse input

Adds 4:3 mouse activation to the original buy phase 7 and sell phase 14
confirmation choices. Widescreen confirmation remains disabled. Keyboard and
controller input keep priority; browsing and quantity have independent scopes.

The two rectangles are captured from original type-25 row production for
`417c30` through `2bec78`, with the Shop draw return `2dbd1c`. Both rows must
complete and the submitted frame must receive a successful presentation ACK.
Owner lifetime, source framework stack, phase, selected item, quantity/price
widget, labels, result mapping, selector state and viewport are retained in an
immutable snapshot. Changed state, native input, focus loss, failed ACK or age
beyond two frames cancels the pending action.

A click focuses through the checked original `11efbc` setter, preserving the
CPU ABI and charging only executed budget. At the exact subsequent `11e830`
read beneath `2bec40`, a one-shot local confirm operand enters the original
consumer. Global pad RAM is not rewritten. Buy/sell continuation witnesses are
`2dc788` and `2dd13c`; an unrelated generic selector cannot consume the click.
Partial checked-setter execution is fatal rather than pretending to roll back.

## Isolated source validation

`tests/test_shop_confirmation_desktop.py` uses the privately supplied pinned
retail ELF and original generated source. No game assets, generated source or
save data are included in this change.

The production coordinator/bridge/kernel test exercises original draw, ACK,
setter, selector and buy/sell confirmation consumer: all eight selected/target
combinations, repeated identical ACK, no replay, thirteen invalidations before
consumption, nine after focus, eight CPU ABI cases, ten no-side-effect refusals
and four partial-execution fatal cases. Original native cancel wins. Inventory
bytes remain unchanged.

Tests deliberately stop when the original confirmation consumer requests the
next phase (Yes: 8/15; No: 5/12). Transaction initializers `2dc810`/`2dd1c4` are
not extracted or executed. This verifies confirmation input and stage selection,
not a completed purchase/sale, full live-game interaction or GPU acceptance.
Text/resource residency and nonselected drawing families remain explicit fixture
boundaries. No user saves are read or modified.

Example from the workspace root:

```sh
AT1_ELF=/private/boot.elf AT1_SYSTEM_MENU_GENERATED=/private/raw \
ASAN_OPTIONS=detect_leaks=0 python tests/test_shop_confirmation_desktop.py
```
