# Source-owned Recipe list cancellation

Right click requests the original Cancel action on a nonempty, settled Recipe list (native list modes 3 and 4). It uses the existing completed-row capture and successful presentation ACK, including the existing actual-packet witness for wide lists. Empty lists, ingredient/confirmation dialogs and unrelated menus are not admitted by this change.

The host validates the actual Recipe getter continuation (`313154` or `3132e4` at PRE `3132e8`), owner/F registers, GP, latched selection and original 48-byte stage stack with return `13cd18`. It requests no focus setter and writes no global pad word. The immutable list snapshot retains the complete recipe IDs, eligibility, item flags, customization, layout, selection and cancel permission. Those are rechecked after the original selection mapping and immediately before the source-owned cancel read (`11e900`). Native input wins, including a disabled confirmation that returns before the cancel read. Lifetime, viewport, focus, failed ACK and expiry invalidate queued intent.

The private-source fixture executes `31341c -> 31add8 -> 142294 -> 11e830`, original list deactivation `14302c`, then original Recipe result-2 branch `313424 -> 313558`. The original stage returns 1 and the source observer retires Recipe ownership. The crafting-confirmation fallthrough throws in the fixture; no crafting transaction, ingredient consumption or user save is executed.

Run the focused fixture with pinned private inputs:

```
AT1_ELF=<private retail ELF> \
AT1_SYSTEM_MENU_GENERATED=<pinned raw AOT directory> \
AT1_WIDE_GENERATED=<pinned text-bound wide composition directory> \
AT1_SYSTEM_MENU_SANITIZE=1 ASAN_OPTIONS=detect_leaks=0 \
PYTHONPATH=tools python tests/test_recipe_cancel.py
```

This proves CPU source behavior, packet witness/ACK admission and no host setter dispatch. It is not a live-game playthrough, GPU visual acceptance, or proof of all crafting screens. The harness contains no retail assets or generated retail source; its dependencies are read privately at test time.
