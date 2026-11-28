# Menu input: main menu, Title and Extra

When a key works in gameplay but stops working on a menu, first identify **which native screen was drawn and presented**. A keyboard lease lets the host's existing directional bindings reach the original selector. It neither overrides the selector's result nor gives the mouse a target. A parent menu and its child never share a lease.

## Follow a missing input

1. For a missing host key, start with [keyboard policy](../../../upstream/runtime/host/keyboard_policy.hpp) and [key mapping](../../../upstream/runtime/host/keymap.cpp). If arrows work but a remapped movement key does not, check the menu's keyboard lease before changing the mapping.
2. For a wrong owner, start in [`Coordinator`](../../../native/at1_desktop_pointer.cpp). `menu_lifetime` tracks the main-menu builder; `menu_keyboard_observe` tracks submenu birth, ready, framework entry/return and original draw completion. `keyboard_menu_binding` consults the [native menu registry](../../../native/at1_source_menu_registry.hpp). The registry gives object sizes, callbacks, stage pairs and each draw epilogue’s register/stack layout, **not** permission to accept input. Title, Extra, their viewers and Save/Load use the dedicated observers below.
3. For a valid owner but no navigation, follow [`system.cpp`](../../../upstream/runtime/runtime/src/system.cpp) → `on_frame_submitted` → `on_frame_presented` → coordinator `flush`. The immutable submission must match the source object, generation, framework scope, phase and current focus/viewport revision. A successful draw callback alone is insufficient. Focus/context loss, source mutation, a failed presentation, an unknown nested modal or teardown invalidates the lease. Returning to a parent needs a new completed draw and acknowledgement (ACK), not just restored RAM. Expiry of a pointer image alone must not repeatedly interrupt a held direction.

`menu_keyboard_observe` uses one sorted static table of source PC, expected instruction and native observer. An unknown PC or changed instruction cancels the session before dispatch. The two shared image-window hooks select Reyvateil only while it is the current owner; otherwise they enter Gallery, which applies its own admission checks. No table entry bypasses source lifetime, completed-draw or presentation-ACK validation. The eight in-game menu draw layouts live beside their source callbacks in `NativeMenuSpec`; the draw-begin address comes directly from that callback entry.

## In-game main menu

`2BF4EC` creates the menu; `2BF064` builds its ordered action IDs in modes 0, 1 and 2. The [main-menu pointer bridge](../../../native/at1_crafting_pointer.cpp) accepts the settled single-column `417C30` widget. At `2BEE10` it captures the native post-draw bounds for the call returning to `2BF688`. At the original selector `11E830`, the bridge may set the focus cell at `menu+1058`; only an accepted selector result makes `2BF5B0` dispatch the mapped action ID. A row number is not an action ID. The crafting entry (ID 14) is absent in mode 0 and conditional on the original availability byte in modes 1/2; it opens [a different Recipe owner](../inventory-and-shop/README.md#crafting-and-the-recipe-list).

Right-click requests original Cancel, not global Back. Require a fresh presented menu (at most two frames old), unchanged selection/flags/layout, cancel-enable `0x400` and the original `menu+28` selector returning to `2BEC6C` with saved caller `2BF5B0`. Native pressed/held input wins, even a disabled confirm. The confirm read `11E870` cannot consume Cancel; only `11E900` can. No focus change or global pad write is needed for Cancel. Main-menu mouse input in wide mode needs matching submitted/presented menu geometry; a movie/mixed-aspect fallback does not authorize coordinates. Keyboard navigation remains independent.

### In-game submenu routes

All rows below are **keyboard** routes. Original framework entry/return (`13CC38`/`13CD68`), draw caller `13CD50`, source stack and callback table distinguish a supported child from an unrelated user of the same widget. Use [`desktop_pointer_fixture.cpp`](../../../tests/desktop_pointer_fixture.cpp) for the native consumers; [`test_desktop_pointer_coordinator.py`](../../../tests/test_desktop_pointer_coordinator.py) builds and drives the fixture.

| Main action | Entry and original consumer | Where admission stops |
|---|---|---|
| Song Magic (5) | `2CADA8`, main return `2BF3B4`; tab `2CAF10` and list `31BFC4` reach `11E830`. | Root stage 0, mode −1. The actor-specific `2CADCC` wrapper is not the same origin. |
| Equipment (6) | `310588`, return `2BF3A4`; draw `30DAFC`–`30DC90`, widget `2C2178` → `11E830`. | Require the live Equipment object and its own framework, not a nested modal. Selector results do not prove equipping an item. |
| Formation (7) | `2C8AA0`, return `2BF3E4`; popup/party/support/list consumers at `2C939C`, `2C9D8C`, `2CA540`, `31BFC4`. | Root plus only children 1/2/3 at object−96, callers `2C85E0`/`2C8610`/`2C8638`. Does not verify party swaps. |
| Status (8) | `2C3D34`, return `2BF3C4`; draw `2C2784`–`2C2A5C`, tab consumer `2C3EF4`. | Separate generation from Equipment even though the two share storage. |
| Cards (9) | `2C6D54` → `2C6C6C` (mode 0, inner return `2C6D64`); root `2C666C` → `2BEC40` → `11E830`. | Only the root and four category stages reached at object−80 via `2C66B0`. Each requires its own draw. Title Extra has a distinct mode-1 origin. |
| Help (10) | `2CD268`, return `2BF404`; track the actual heap allocation at `2CD280`. | Only root and stage-1 child via `2CCF34`; retire at `2CD308` **before free**, even if bytes persist. |
| Install (15) | `312400`, return `2BF468`; menu, list, slot and numeric consumers culminate in phase-4 popup call `3120BC` → `2BEC40`. | Only original chain 0→1→2→3→4. Targeted entry `312498`, phase 5 and flag 512 are excluded. A Yes/No result does not verify installation. |

### Save and Load slots

Start in `Coordinator::save_observe` / `save_binding`. The same `30C098` loop and `30BD4C` slot handler serve three distinct origins. Do not accept a shared singleton or matching slot index as proof of origin.

| Origin | Required chain | Admitted screen |
|---|---|---|
| Main Save | `30C4E8` from `2BF33C`, loop return `30C548`; wrapper + loop = 48 bytes | Mode 3 phase 2, slots 0–11; also **phase 10, message 17 only**, with the visible initialized Yes/No widget at object+308. |
| Main Load | `30C3E0` from `2BF34C`, loop return `30C438`; wrapper + loop = 64 bytes | Mode 2 phase 2, slots 0–11. The original handler rejects empty-slot confirmation. |
| Title Load | `30C3E0` from `2D3CA4`; entry SP+80 identifies the suspended Title object. Check the saved returns, stage 3 and selected action 1. | The same mode-2 slot restrictions, but a separate origin and submission identity. |

`30C314`–`30C334` captures the completed draw. A mode/phase change needs a new ACK. For overwrite, `309934` → `2BEC40` uses the original Yes/No mapping; No-confirm maps to result 2. Format, other messages, progress and I/O are not admitted. Test at the slot/popup result, not by running the disk loader or writer on a user's card.

## Title and Extra

[`at1_title_source.hpp`](../../../native/at1_title_source.hpp) separates `observe_title_source` (root), `observe_title_extra_scope` (suspended parent) and `observe_title_load_scope` (Load caller). They return observations, not leases. In particular, Load does **not** acquire the root timeout, popup or child-pending predicates. [`SourceModalSession`](../../../native/at1_source_title_session.hpp) holds identity/readiness/suspension; its `begin` preserves flags, `end` clears identity/readiness and leaves child pending, and `reset` clears all. Generation and ACK belong to the coordinator.

Title entry `2D3DB0` from `14377C` admits only the initialized phase-3 root of `2D3E60`, before its idle timeout. Initializer `2D3A48` compacts **actions**, not fixed screen positions: New Game (0) and Options (3) always exist; signed Load availability must be positive for 1, and the Extra flag must be set for 2. Cancel is neutral here. Require a completed `2D3504`–`2D358C` draw. Confirmation at `2D3C18` suspends Title before dispatch, including non-framework children; return `2D3D9C` does not restore its ACK.

Extra opens only on Title action 2: `2D438C` returns to `2D3D0C`. [`observe_extra_source`](../../../native/at1_extra_source.hpp) authenticates the seven-row popup and parent scope. Complete draw `2D4168`–`2D41B4` before accepting keys. Native selection at `2D42B4` suspends Extra before opening **any** viewer; `2D4378` releases the suspension. Selecting a row does not authorize its child. Row 2 has no child input owner here.

| Extra row | Coordinator route | What the child must prove |
|---|---|---|
| 0 · Cards | `keyboard_menu_binding`, Extra → `2C6D70` → `2C6C6C` | Mode 1, saved Extra caller `2D42FC`, inner return `2C6D80`, suspended Title/Extra and row 0. Root and four category children require separate ACKs, as in mode 0. |
| 1 · Reyvateil | `reyvateil_observe` / `reyvateil_binding`, entry `2D5984` | Full three-actor root only: the initializer compacts available labels, but the updater maps ordinals to fixed IDs **1/2/7**. Require the opened popup, portrait `302 + ordinal` requested and current, and completed image renderer. Stage 1 permits its own three-option popup. Only option 0 at cached level zero admits stage 4, via `2D50B0` and initializer witness `2D5658` for that frame serial; **Cancel only**. Stages 2/3/5 and child Song Magic remain closed. |
| 3 · Grathnode | `grathnode_observe` / `grathnode_binding`, entry `2D685C` | Eight category cells, first four disabled; a category switch rebuilds the original group-16, mode-3 list. Require the selected mapped ID to match the cached detail ID and the complete `2D663C`–`2D66A0` draw; not a proof of detail pixels. |
| 4 · Gallery | `gallery_observe` / `gallery_binding`, entry `2D75F4` | Current **and** requested image equal the signed table ID, not the compact ordinal. Built-ins 54/55 survive zero unlock flags. Require positive alpha and image completion through `134C34` → `1345E8` → `1348A4` in the same draw. Square hides the overlay, **not** the image: require list/label completion only when visible. |
| 5 · Movie Theater | `movie_observe` / `movie_binding`, entry `2D7034` | Compact 23 records, always retaining index zero; bind labels and movie/music/auxiliary IDs. Style 7 has ten visible rows. Suspend at `2D6F30` before playback; exact return `2D7018` plus fresh draw/ACK before keys can resume. |
| 6 · Music Hall | `music_observe` / `music_binding`, entry `2D6BDC` | Compact 99 availability records; the original `2D6B54` reads the mapped track ID, not the row, and calls `148B84` only for nonnegative IDs. Init completion `2D6B44` uses `13CCA4` or `13CCDC`, not update return `13CD18`. Require a nonempty map and completed `2D699C`–`2D69F0` draw. |

The [media row readers](../../../native/at1_source_media.hpp) retain full compacted identities: equal counts do not establish equal rows. `observe_music_source(..., require_map=false)` is for construction/reinitialization; it is not a route past map equality for normal input. For Gallery, candidate revocation and collected-evidence cleanup are distinct; do not discard another frame's evidence when rejecting an incomplete draw. Reyvateil has a different overlay rule: Square hides overlays in stages 3/5, **not** admitted stages 0/1.

## Verification routes

- **Keys work briefly, parent fires during a child, or confirm replays:** run `python -m pytest -q tests/test_desktop_pointer_coordinator.py tests/test_wide_evd_keyboard.py`. The [EVD test](../../../tests/test_wide_evd_keyboard.py) uses a remapped key and the original result map; EVD keys can survive aspect fallback, but EVD mouse remains tied to a matching classic image. Recipe and battle also bind keys to their own stage generation; do not copy main-menu geometry to them.
- **Private prerequisites:** set `AT1_PRIVATE_ROOT` to the private tree with `retail-files/SLPS_256.04` and `generated/retail-2f0a3fe2-text-ascii`. Use the actual output of [`instrument_text_units.py`](../../../tools/instrument_text_units.py), not raw units with that directory name. [`test_menu_keyboard_instrumentation.py`](../../../tests/test_menu_keyboard_instrumentation.py) checks pinned source, composition and System's overlapping unit. Edit the [keyboard transform](../../../tools/instrument_menu_keyboard_units.py), not generated AOT; preserve [build order](../../../tools/build_windows.py) and direct canonical source ownership.
- **Source predicate or map changed:** use the [registry differential](../../../tests/test_menu_registry_components.py), [Title root/Load/Extra/session](../../../tests/test_title_source_interface.py), [Extra and Music adapters](../../../tests/test_extra_source_interface.py) or [media row](../../../tests/test_source_media_rows.py) fixture as appropriate. Pair these with the coordinator test: a source observation does not show that a draw was acknowledged.
- **Viewer draws or dispatch:** [Reyvateil root](../../../tests/test_reyvateil_source.py), [options](../../../tests/test_reyvateil_child_source.py), [deeper stage routing](../../../tests/test_reyvateil_deeper_source.py), [draw](../../../tests/test_reyvateil_draw.py), [Gallery](../../../tests/test_gallery_source.py), [draw buffer](../../../tests/test_draw_evidence_buffer.py) and [Grathnode](../../../tests/test_grathnode_source.py) isolate different boundaries. Source-handler fixtures do not establish real media playback, portrait rendering, full menu traversal, or save compatibility. Missing private inputs are a skip, not gameplay evidence.
