# Inventory, crafting and Shop input

Start with the **native phase that consumed the event**. An Items category tab, a filtered row, a target card and a Shop quantity arrow can all be drawn with shared primitives; they have different owners and selectors. Never use a coordinate click as “confirm whatever is currently selected.” See [menu input](../menus/README.md) for the parent menu, keyboard leases and presentation path.

## Shared pointer checks

[`Coordinator`](../../../native/at1_desktop_pointer.cpp) joins the source lifetime and original draw to the frame submitted by [`system.cpp`](../../../upstream/runtime/runtime/src/system.cpp). The matching successful presentation acknowledgement (ACK) publishes only the selected color's renderer-confirmed geometry and immutable action map. This common receipt is required in classic and wide modes; a source packet witness alone cannot admit hits. At event consumption, recheck the live owner/generation, phase/stack/return chain, current mapping, focus and viewport revision. The exact displayed image may be retained; a queued action still expires against its event clock. Do not substitute later RAM or a newer draw for the acknowledged image. An unknown child blocks the parent. Native keyboard/controller input takes precedence even if the original selector then refuses it.

For selection, the [checked setters in `kernel.cpp`](../../../upstream/runtime/runtime/src/kernel.cpp) call the **original** focus or scroll routine on its registered running EE thread. They check source fingerprints, current CPU/stack, budget and native return, preserve the CPU ABI except the required result/latch and charged cycles, and refuse invalid input before changing state. An unexpected partial call is fatal; do not continue with partly changed guest RAM. Mouse confirmation is a local, one-shot operand at `11E870`; Cancel uses the distinct `11E900` read (quantity uses the numeric control instead). Do not rewrite global pad state or synthesize an accepted return.

## Items

`Coordinator::items_observe` → [Items list bridge](../../../native/at1_items_pointer.cpp). `2C5408` creates a 29,472-byte stack owner, `2C54A4` marks readiness after registration, and `2C54BC` retires it. At main phase 0/depth 1 the category is 0–7; a nested confirm/target takes ownership rather than exposing the list underneath.

| Symptom / surface | Native producer → consumer | Focused test |
|---|---|---|
| Wrong item after scroll, wheel confirms, or category selector steals a click | Mode-3/4 type-25 list at owner+2704. `set_items_pointer_focus` runs `142F00` → `11F31C`, refreshes the latched ordinal, then `2C4CA8` maps the actual filtered ID from owner+23104. The list selector runs **before** mapping: allow one confirm only on the matching list evaluation (at most two frames), never the earlier category selector. Wheel moves one adjacent eligible row without wrap or confirm, retiring old geometry. Right-click exits via `142294` → `14302C` → stage exit `2C4EFC`, without moving focus. | [List integration](../../../tests/input/test_items_desktop_pointer.py), [cancel](../../../tests/test_items_list_cancel.py), [wide rows](../../../tests/input/test_wide_items_desktop_pointer.py), [wide cancel](../../../tests/test_wide_items_list_cancel.py) |
| Category or empty list does not respond | [Category bridge](../../../native/at1_items_categories.cpp): original strip `2C44CC`–`2C479C`, eight completed type-25 records at `117E68`. At `2C4AD0`, `select_items_category` calls original `11EFBC`; the game rebuilds the filtered list. Refuse overlapping borders. A category change retires the old row map and pending confirm. An empty category can still switch tabs; right-click is **cancel only**, with a separately sealed zero-count/zero-scroll/zero-cell snapshot and original cancel permission. No fake row or wheel target. | [Category setter](../../../tests/test_items_category_kernel.py), [tab integration](../../../tests/test_items_category_desktop.py), [wide tabs](../../../tests/test_wide_items_category_desktop.py), [empty initializer](../../../tests/test_items_empty_source.py), [empty Cancel](../../../tests/test_items_empty_cancel.py) |
| Yes/No chooses the wrong option | [Confirmation bridge](../../../native/at1_items_confirmation.cpp): phase 1, depth 2 with saved parent phase 0. Both original `417C30` popup rows at owner+28224 must render. `select_items_confirmation` runs `11EFBC` before `2BEC40`; original `2C5204` handles the result. Right-click cancels without focusing. Mouse admission requires the common renderer receipt for both popup rows in classic or wide mode; keyboard ownership remains separate. | [Popup integration](../../../tests/test_items_confirmation_desktop.py), [setter and refusal paths](../../../tests/test_items_confirmation_kernel.py) |
| Target picks the wrong actor, or an all-party click moves focus | `items_target_observe` → [target bridge](../../../native/at1_items_target.cpp). `328518` must return to Items at `2C4F80`. In stage 0, convert the row-major selector to column-major card storage; `select_items_target` calls `11EFBC`, then original `328050` maps the actor. In stage 1 require all-highlight mode, disabled navigation and return `328414`; clicking any eligible card confirms **the party**, with no focus setter. Right-click invokes native Cancel; stage 2 is an input-free animation wait. | [Single-target integration](../../../tests/test_items_target_desktop.py), [setter](../../../tests/test_items_target_kernel.py), [all-target integration](../../../tests/test_items_all_target_desktop.py) |

**Each surface retains its semantic checks.** Rows, tabs, popups and target cards all require the common displayed-geometry receipt, including its actual aspect and successful Present. Empty-list cancellation requires the strip's packet proof. For a target, require the type-14 frame/shadow endpoints, completion of each visible card at `2C1014` and the exact grid/visible-card mask. Disabled, missing, transparent and overlapping cards are not fallback targets. See [packet witness](../../../tests/ui/test_party_frame_witness.py), [wide single target](../../../tests/test_wide_items_target_desktop.py) and [wide all-target](../../../tests/test_wide_items_all_target_desktop.py). A proved target grid does not certify a different popup; Yes/No needs its own complete rendered group and live modal identity.

### Item effects and inventory mutation

If the right actor was selected but HP or quantity is wrong, leave the pointer adapter. Follow the original single-/all-target callers to [native item effects](../../../native/at1_item_effects.hpp): `healing_range` at `327DA0` reads the two source effect records; `apply_vital_delta` at `184FF4` applies HP/MP changes bounded by the retail form and live maximum; `consume_inventory_delta` at `31ABE0` bounds nonpositive inventory changes. [Resource instrumentation](../../../tools/instrument_resource_units.py) installs the continuations. Original code chooses targets, RNG, whether the effect took place and audiovisual feedback; grants and fallback paths remain original. No new save fields.

Use [original effects](../../../tests/test_items_original_effects.py) and [native/original equivalence](../../../tests/test_native_item_effects.py) for healing, including full HP (no use) and all-party healing (one item per successful use, not per actor). [Mouse effects](../../../tests/test_items_mouse_effects.py) joins the single-target selector to the actual effect in isolated RAM; set `AT1_NATIVE_ITEM_EFFECTS=1` for native hooks. All-party input and all-party effects have separate tests, not a combined live-use receipt.

## Crafting and the Recipe list

1. **Open crafting.** In [the main-menu bridge](../../../native/at1_crafting_pointer.cpp), original `2BF5B0` maps the clicked row to action 14, then `3174B4` → `31741C` allocates the Recipe object. The entry bridge rejects `Consumer::recipe`; it does not know recipe rows. Original wrapper result −1 cancels, otherwise original `196030(result)` handles the outcome. [Crafting-entry test](../../../tests/input/test_native_crafting_pointer.py) observes that boundary; it does not create an item.
2. **Hit a visible recipe.** `Coordinator::recipe_observe` → [Recipe bridge](../../../native/at1_recipe_pointer.cpp). For allocation `R`, list `L=R+2400` and generic selector container `G=L+16`, draw `312C48` → `31ADF4` → `142730` → `142338`. At `117E68` capture the one actually rendered type-25 highlight. Reconstruct other visible cells only from that origin and the original frame records, including scroll/offset and real gaps. Admit settled modes 3/4, wholly visible enabled rows, ordinary IDs 0–565; refuse sentinel 566, animated rows, clipping and changed maps. The actual cap/fill/row packet witness feeds the common renderer receipt; it does not independently admit wide input.
3. **Map before confirming.** At `3132E8` with getter return `313154` or `3132E4`, `set_recipe_pointer_focus` requires at least 192 budget units, runs `142F00` → `11F31C` and refreshes `r15` from `G+1088`. Original code maps the filtered ordinal at `L+20416` to the recipe ID. Only after that cached ID agrees may `11E870` feed the original selector in `31341C` → `31ADD8` → `142294` → `11E830`. The update's `313424` branch enters stage 1 only on the game's accepted result. A setter at the shared selector would be **too late** for the ID mapping.
4. **Scroll or leave.** `scroll_recipe_pointer_focus` steps to one adjacent row without wrapping, can cross the visible window and never arms confirm. After a step, discard queued clicks until the next ACK. Right-click needs a nonempty, settled list with native Cancel enabled; it uses the exact stage stack and `11E900` without a setter. `313558` retires the scoped operand; back does not enter crafting confirmation.
5. **Diagnose ingredients separately.** `31357C` uses `18895C` to look up the stock descriptor and up to four ingredient IDs. `313B00` consumes a **status, not a success flag**: 0 → stage 4; 1 → stage 3; 2 → stage 6 with possible stage 2; 3 → warning stage 10. Preserve the original ownership/status bytes, validity, quantity (<2 on the applicable material branch) and type-7 pool tests. The adapter must not write ingredients, eligibility, recipe results or inventory. The bounded source fixture controls the `2D7AA4` validity endpoint and stops short of proving a completed craft.

For mapping/setter issues use [recipe source](../../../tests/input/test_native_recipe_pointer.py) then [desktop integration](../../../tests/input/test_recipe_desktop_pointer.py); for coordinate or queue regressions use [wide rows](../../../tests/input/test_wide_recipe_desktop_pointer.py), [wheel](../../../tests/input/test_recipe_wheel.py) and [Cancel](../../../tests/input/test_recipe_cancel.py).

## Shop

The world/NPC stage `2E4BD4` calls `2DD488` (return `2E4BFC`), not the inventory menu. `Coordinator::menu_keyboard_observe` authenticates the source object, saved parent callback and all 17 registered stage pairs. Draw `2DBBA8`–`2DBD68` must complete. `shop_observe`, `shop_quantity_observe` and the [Shop bridges](../../../native/at1_shop_pointer.cpp) then select the phase-specific surface. Recheck Shop ID, mapping, focus, price/quantity where applicable, and each phase's own presented ACK. All listed phases support their existing keyboard navigation in wide/aspect fallback. Shop mouse input uses the common selected-color geometry receipt in classic and wide modes, with a separate immutable action map for each list, quantity panel or confirmation popup.

| Phase | Pointer route | Original result / nearest test |
|---|---|---|
| 1 · Buy/Sell | `ConfirmationBridge`: both `417C30` rows complete with return `2DBD1C`; `2DBFD0` → `2BEC40`, selector continuation `2DBFE8`. Root has no item/quantity identity yet. | Buy → 2, Sell → 9, Back → 16. [Root](../../../tests/test_shop_root_desktop.py) |
| 3 / 10 · buy/sell list | `Bridge`: mode-5 `429510`, five type-11 rows (271×44, pitch 54); at `11715C` params are at SP+272, **not** type-14 SP+416. `set_shop_pointer_focus` runs the original list setter before original `2DC1F0` / `2DCC9C` handlers map the item. Wheel adjusts, never confirms. | Confirm → 4/11; Cancel → 1. [Source handler](../../../tests/test_shop_browsing_source.py), [desktop list](../../../tests/test_shop_desktop.py) |
| 6 / 13 · quantity | `QuantityBridge`: `30944C`–`309578`; click only actual arrows, wheel only numeric highlight. Six local pressed reads in numeric consumer `11F7E4` retain clamp, step and range; require enabled control and in-range value. No quantity RAM write. | Confirm → 7/14; Cancel → 3/10. [Quantity](../../../tests/test_shop_quantity_desktop.py), [instrumentation](../../../tests/test_shop_quantity_instrumentation.py) |
| 7 / 14 · Yes/No | `ConfirmationBridge`: same two-row widget, now bound to selected item, quantity/price and mappings. `select_shop_confirmation` focuses; positive operand only for original continuations `2DC788` / `2DD13C`. | Yes → 8/15; No or Cancel → 5/12. [Confirmation](../../../tests/test_shop_confirmation_desktop.py) stops before transaction initializers `2DC810` / `2DD1C4`. |

Right-click requests native Cancel only on the current acknowledged phase, without changing focus or quantity; no global Back or transaction permit. For wide rendering work, [Shop highlight witness](../../../tests/test_shop_wide_witness.py) checks all nine actual cap/fill endpoint pairs for the selected row. It proves neither full preview layout/clipping nor GPU presentation. The pointer gate additionally requires the complete renderer roster, effective clip, selected color generation and successful Present. A refused or clipped group remains noninteractive.

## Run and stage the right fixtures

- From the repository root, set `AT1_ELF` and `AT1_SYSTEM_MENU_GENERATED` to the exact private retail ELF and **raw** matching AOT for the Items/Shop CPU fixtures. Wide and combined fixtures also use `AT1_WIDE_GENERATED` (matching text-instrumented input). Example: `PYTHONPATH=tools AT1_SYSTEM_MENU_SANITIZE=1 ASAN_OPTIONS=detect_leaks=0 python tests/test_items_empty_cancel.py`. The crafting-entry and standalone Recipe runners use `AT1_PRIVATE_ROOT` instead. Check the linked runner for its inputs; a private-input skip is not acceptance.
- For source drift or an incomplete desktop receipt, start with [`instrument_recipe_pointer_units.py`](../../../tools/instrument_recipe_pointer_units.py) and [`build_windows.py::NATIVE_TRANSFORMS`](../../../tools/build_windows.py). Compose desktop Recipe after dialogue/desktop pointer and before menu keyboard, in a fresh output; do not patch generated units or weaken full-unit/ELF checks. Canonical `native/` sources, [ordered source profiles](../../../tools/input_source_profiles.py) and receipt hashes must agree. Shop `.hpp/.cpp` are required by desktop and menu-keyboard **without Recipe**, exactly once in the Recipe profile. Use [desktop-only staged link/closure](../../../tests/input/test_desktop_shop_closure.py) and [receipt profiles](../../../tests/input/test_pointer_receipt_profiles.py) to distinguish missing/mutated sources from gameplay faults.
- These routes establish native source behavior, CPU/ABI state and bounded packet/ACK handling. They do not establish GPU image quality, completion of a purchase/sale or craft, live campaign reachability, or compatibility with a user's save. Test end-to-end changes on an isolated card and settings with the normal PLAYER.

## Phase 2: Soleil Stone sequence

In the pinned Japanese game, map `0x291` can offer actor 397's single Soleil Stone before the memorial conversation (Event 391). Sharing Core uses the original recipe event gate: recipe `0x6d` selects its branch of Event 392 only after Event 391. The craft menu does not own that prerequisite.

The [field action admission](../../../native/at1_field_progression.hpp) leaves the actor and original spatial conversation trigger in place. It rejects early actions on this exact actor/payload after the flashback (Event 390), before entering the original action frame. Once the original conversation ran, the original pickup and craft code take over. Neither path writes event flags or inventory from the host. This does not repair saves that already spent the stone.

The [source-bound CPU test](../../../tests/test_field_progression.py) uses the real pickup entry for both stock and candidate. It checks admission and repeated deferral, not the complete in-game route.

## Misha: early Ocarina craft

The trading-card recipe can legitimately craft the Sea Breeze Ocarina before the
level 9 request. Stock craft event 974 checks recipe 110 and Misha's presence,
but not completion of her conversation (Event 973). The port only filters that
premature scene at `1970B8`; the original grant at `31523C` still runs. When
Misha has asked for it, the original rest refresh (`3274A0`) checks for the item
and marks rest row 59 pending. Its authored late handoff (Event 975) already
excludes Event 974, so an early item can be handed over without recrafting.

The [source-bound CPU test](../../../tests/test_field_progression.py) runs the
stock and patched admission handlers and the original rest row evaluator and
selector. It does not execute the full craft UI, inn scene, or save/reload.

## Installation lessons after both introductions

The first-installation scripts (Aurica 954 or Misha 956) originally rejected
the other heroine's follow-up introduction (858 or 857). Hearing both before
resting could leave only the follow-up lesson eligible. The first lesson now
ignores that one conflicting predicate while the follow-up is still pending.
The follow-up lesson (860 or 859) waits for the selected first lesson to finish.
The original inn, party, prerequisites, completion, dialogue and reward owners
still apply. This also covers a save with both introductions but neither lesson
played; it does not rewrite a previously played lesson.

The retail-AOT predicate test covers both heroine orders at all four authored
inn variants, including missing party members and repeated rest eligibility.

## Shurelia's level 5: what the predicates establish

One prerequisite conversation is an authored route, not automatically a
softlock: EVD 822 is eligible at world node 156 with Don Leon (818), or
at 162 with Hama (820). EVD 823 at node 165 has distinct one-ring branches
and a two-ring branch. The CPU test executes these stock predicates. This
does not establish that the school node remains accessible in PLAYER;
investigate world-node selection or state on a reproduction before
rewriting either prerequisite.

## Tenba laboratory: scripted return onto solid terrain

EVD 81 can run in field 261 (`D005_002_11`) with Misha present
and neither event 373 nor event 252 completed. Unlike the independent Hotaru entrance
denial in field 3 (`Q03`), this scene explicitly transfers the party. Its
keep-position command at EVD offset `0x674` loads field 260 (`D005_002_10`)
and retains Lyner's X/Z. Running the original command and placement against
the retail loader's decoded grids places samples from the trigger, including
(13.5, 42.5), on a solid destination cell. The normal reverse doorway from
261 to 260 lands at (18, 38), which has a flat walkable surface.

After the destination grid loads, the port changes only the placement
arguments for this exact scripted command, and only if the carried position
is a single full solid cell and the authored doorway landing is a single
flat walkable cell. The original transition, event restrictions, dialogue,
orientation and completion still run. The AOT regression drives the real
placement entry with the corresponding cell records and checks unrelated
callers, changed commands and valid carried positions. The full scene has not
been played in PLAYER; this does not establish that the separate report from
the start of Phase 3 is the same defect.
