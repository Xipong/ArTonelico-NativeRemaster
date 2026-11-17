# Original Items effect acceptance in isolated RAM

These tests extend beyond the previous recording-only item-effect endpoint.
They load the exact private retail ELF and use its unmodified item definition
and limit tables. No game assets, saves, generated retail code or extracted
binary data are committed.

`test_items_original_effects.py` executes nineteen pinned original functions:
item category/index/definition lookup, the two effect-range records, the game's
RNG and 64-bit multiply helper, actor lookup/getter/bounded increment, party
lookup/count, single-actor and all-party effect handlers, and inventory delta.
Items 119–122 exercise injured, full-HP and clamped-healing states. Both original
effect handlers consume exactly one item when healing takes effect and none
when everybody addressed is already full. All-party consumption is once per
use, not once per actor.

`test_items_mouse_effects.py` connects the production pointer coordinator and
presentation ACK to the checked original focus mover, complete original
selector, original stage-0 consumer, original healing and original inventory
update. It checks each of eight actors, HP clamping, full-HP no-use, click replay
and focus-loss rejection. The host never assigns HP or decrements the inventory;
only the original guest statements perform those mutations.

The fixtures initialize controlled actor HP, party membership, quantity and RNG
state in a separate process's RAM, not a user save. Sound, effect-message display,
animation scheduling and unrelated UI updates remain explicit boundaries.
The all-party effect handler and its mouse adapter are covered separately, not
claimed as a single combined all-party live-game run. This is source/CPU
acceptance, not a live game session or GPU/Windows visual acceptance.

Run with `AT1_ELF` and `AT1_SYSTEM_MENU_GENERATED` pointing to the exact private
retail inputs; use `CXX='g++ -mavx2'` and `ASAN_OPTIONS=detect_leaks=0` where
LeakSanitizer is unavailable. Both runners enable ASan and UBSan. Unknown source
hashes, jump-table edges, I/O accesses and unexpected service calls fail closed.
