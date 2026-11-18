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

## Native campaign effect state

The resource AOT stage now installs native handlers at three existing
continuations. At `0x327DA0`, the original item-definition lookup supplies
the two effect records and C++ builds the HP range from them. At `0x184FF4`,
the original actor lookup supplies the save-backed record and C++ applies HP
or MP changes, including the retail form-specific limits and the actor's live
maximum. At `0x31ABE0`, C++ applies and bounds nonpositive changes to the
inventory quantity byte. The original callers still select the item and
targets, draw RNG values, decide whether the item had an effect, and schedule
sounds and animations. Item grants still run their original campaign event
logic. The native handlers add no persistent state or save fields.

The producer checks the exact retail ELF, the source bodies and the generated
entry mappings. The original statements remain reachable for debugger watch
mode, short cycle budgets, other stats, and inputs outside the handlers'
direct RAM bounds.

`tests/test_native_item_effects.py` runs both the original and instrumented
single-target and whole-party healing callers on the retail ELF. It compares
32 MiB of RAM, the GPRs, HI/LO, return PC, remaining guest cycles, and the
sound and animation service calls under ASan and UBSan. The same test covers
direct HP and MP updates, signed overflow and quantity clamp behavior, plus
fallbacks. The existing mouse fixture also accepts `AT1_NATIVE_ITEM_EFFECTS=1`
to exercise the production effect hooks after the checked pointer selector.
