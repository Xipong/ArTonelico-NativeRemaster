# Recipe list mouse wheel

Wheel input now moves the original Recipe list selection by one adjacent row under the pointer. Both native list modes (3 and 4) are supported. The original `142f00 -> 11f31c` setter/clamp owns selection, scroll bounds and cached row flags; the following original Recipe mapping resolves the newly selected recipe. The host does not write a fabricated scroll value, global pad input, confirmation result, or crafting outcome.

The wheel route requires the existing immutable presented list snapshot, matching source owner/generation, focus, viewport, fresh successful ACK and settled list geometry. Wide lists retain their actual cap/fill/row packet witness. Pointer coordinates outside the captured rows, empty lists, disabled rows, stale state and simultaneous native keyboard/gamepad input are refused. There is no wrap at either list boundary.

`scroll_recipe_pointer_focus` shares the checked original setter executor with click selection, but permits only `selected-1` or `selected+1`. It can cross a visible-row boundary; ordinary click selection remains restricted to currently visible rows. The executor verifies the original setter/clamp fingerprints, EE thread/scheduler/stack/caller identities, CPU/budget invariants and resulting original scroll/cache. Partial execution is fatal rather than a false rollback.

A successful wheel step retires the pointer image and its queued commands until the next render ACK. A click queued behind a wheel cannot accidentally confirm a different recipe. No confirm pulse is created; the authenticated keyboard lifetime remains separate.

`tests/test_recipe_wheel.py` reuses the pinned private source extraction from the Recipe cancellation fixture. It executes every adjacent position for counts 1, 9, 16 and 566 in both modes, full CPU restoration checks, refusing guards, fatal partial-execution cases, original 4:3/wide edge scrolling, stale queued-click suppression and packet/ACK negatives. The cancellation fixture's text replacements now require their exact expected count before producing temporary test source. The companion cancellation and existing click fixtures remain regression tests.

Run with `AT1_ELF`, `AT1_SYSTEM_MENU_GENERATED`, `AT1_WIDE_GENERATED`, `PYTHONPATH=tools` and `AT1_SYSTEM_MENU_SANITIZE=1` as documented in `native-recipe-right-click.md`. Tests use isolated RAM and private source at runtime; no retail assets or player saves are published. CPU/source and packet-witness evidence is not a live-game or GPU visual acceptance claim.
