# Source-bound UI text

Use this path for a retail string that is measured or drawn in Japanese when a Russian UI record exists. A caption already painted in a sprite is a [texture caption](battle-typography-source-boundaries.md), not a missing string. New PC settings text has a [separate view model](../settings/native-pc-settings-model.md). The authenticated single-line label owners below bypass the generic guest glyph draw.

## Direct strings and their owners

[The UI package](../../../localization/RU_OPENING.md) is `.at1ui`, separate from story `.at1ru`. The opening package contains 264 source-bound ELF records, including the reviewed ID 49 caption; 263 are direct-render candidates. `SLPS_256.04:ui/cstr/0092e128` (`使用【%s】`) is bound but not substituted: a formatted result needs its own producer. Equal bytes at an unrelated address never authorize translation.

[Native UI text](../../../native/at1_ui_text.cpp) validates the exact retail ELF, converts a file span through a single `PT_LOAD` mapping and checks the NUL-inclusive original against guest RAM. The [instrumenter](../../../tools/instrument_ui_text_units.py) takes begin/end/threshold hooks and the ordering of existing copy and metric observers from the [UI binding](../../../config/game-bindings/slps-25604-ui.json). Do not add a second delegated metric write. All addresses below are guest virtual addresses.

| Source | Consumer and effect |
| --- | --- |
| Main menu | Table `0x890b40` has fourteen `{pointer, native ID}` rows. `0x2bf1d0` builds items; `0x11e274 → 0x11e0ec → 0x11e16c` assigns the pointer to widget+24. The original type-15 constructor `0x116510` builds the text object; the draw reaches `0x13233c`. Do not change type, selector or menu outcome. |
| Character names | `0x185120` checks index < 8 and returns an original pointer from `0x6f2028`. The **Items target card** below has a native draw; other callers of the table and the battle name sprites are separate. |
| Generic measure/draw | At the original pre-prologue entries `0x132af0` (`a0` object) and `0x13233c` (`a1` object), check GP, exact source pointer/bytes, font, bounded scope and capacity. Substitute only the object's text pointer, then restore it before the original `s0` restore at `0x132e34`/`0x1324fc`. Preserve style, typewriter and selection. The native threshold observer is at `0x132c0c`. |

Configure [the UI API](../../../native/at1_ui_text.hpp) after story/core and before boot or first allocation, using the same font profile. An empty package disables UI. Prewarm the 161 owned scalars (66 Russian, 95 printable ASCII) before allocating, even in a UI-only configuration. Present mode reserves its immutable payload in the **one shared guest allocation**: `reserve_external_text_blob` → `ensure_external_text_blob` at an admitted entry → `external_text_address` for the exact subspan. UI neither guesses free memory nor allocates a second pool. The core observer delegates to UI before its own early returns; the core owns glyph-cache fills and metric writes. Gate state restore/warm reset with `state_requires_cold_boot`; memory-card saves remain original.

Unknown sources, unsupported controls, non-present mode and safe pre-initialization failures keep the original path. Active scopes survive budget yields, keyed by frame, object and target. Drift of already published bytes/pointers or revocation of an active scope is fatal, not a reason to continue with stale guest pointers.

## Native menu labels and Items target names

`draw_menu_label` admits three original callers of `0x13233c`: the fourteen main field menu type-15 labels, the four stock System type-16 choice values, and the Items mode-0 type-15 target name. It verifies the saved caller chain, object and original source bytes. The Items producer still calls `0x185120` with `card+112` and stores its pointer in `card+332`: descriptor `card+308`, source template `0x418230`, list call return `0x2c09b8`. An identical actor string in Formation or another list does not grant access.

The instrumenter decodes the source-bound CP932 character identities once from the ELF; localized glyph codes come from the existing UI package. There is no retail glyph tile, cache key, or width lookup during these draws. Both scripts (including a mixed line) use the default private bundled face from `assets/fonts/profiles.json`. The native label outline provider measures a 96px tile and exact advance from that face, not from a scaled 24px bitmap. The Windows PLAYER prepares the exact private face on the EE owner before the game loop. That session pins the admitted bytes and owns its GDI context until the owner exits; loading the catalog, reading the font, and verifying GDI's selection no longer happen when a menu or dialogue first needs a glyph. An uncached glyph still computes its original outline and advance, without reopening the TTF. Changes to the bundled label face take effect on the next launch; the separate 24px font API still revalidates mutable font inputs. The shared layout in [at1_native_ui.hpp](../../../native/at1_native_ui.hpp) sets role metrics in logical pixels before rasterization:

| Role | Cell | Baseline below anchor | Alignment | Scissor |
| --- | ---: | ---: | --- | --- |
| Field menu item | 18 | 14 | Left pen | Original 640×448 source viewport |
| System setting value | 16 | 13 | Visible ink centered | Original 640×448 source viewport |
| Items target name | 18 | 14 | Left pen at card (+17,+9) | Original 192×94 card |

Whole runs are admitted against actual ink bounds; overflow does not shrink or clip a label. Pen positions, the live card dim tint, and fade reach the same native canvas painter. The 4× source coverage is independent of render percent; the existing host compositor takes logical coordinates and projects to the active extent once. This slice does not change the render-scale setting or renderer target selection.

Keep the original `0x10694c` flush of queued chrome before submission, including a yielded flush. On this authenticated lane the hook retires without writing an original glyph packet, including native renderer refusal (diagnostic, no secondary renderer). Unmatched callers and unsupported widget types keep the existing original path. Mode 5 (animated overlay), the numeric glyphs, other name-table consumers and the stock System's sprite labels are outside this slice.

[Producer/consumer fixture](../../../tests/test_native_ui_text.py): actual AOT menu publication, text constructors and type-15/16 draw/unwind; JP, RU and mixed text; old bank pointers disabled on the admitted draws; original fade/tint, scissor, unchanged guest packet cursor on acceptance/refusal and foreign caller rejection. The same suite checks real TTF character coverage. The native font callback and packet flush are controlled on Linux; neither this fixture nor [offscreen shader tests](native-ui-render-slice.md#verification) establishes visual Windows PLAYER acceptance.

## Copied strings and external choices

A popup can reach measure/draw after original `strcpy`, with no ELF pointer left in the object. At delegated `0x13f2e8`, [copied_dialogue](../../../native/at1_ui_text.cpp) authenticates the original source in `s8`, one of five 480-byte slots, the copy at slot+244 (234-byte bound), text object at slot+64, retail GP, native ID and the original 112-byte frame/caller. It checks saved returns `13f3d8/13f408/13f438/13f4ac` and their source JAL. Retire the old derived slot before delegating. Only [present_external_dialogue](../../../native/at1_text_overlay.cpp) plans and publishes the translated layout; never write Russian into the retail copy buffer. Each reuse starts a fresh generation even if address and bytes repeat. Changes to native ID, selector or pointer expire it; unknown sources revoke it. Do not loosen the story wire grammar to admit copied-UI controls.

For EVD choices the source owner binds a generation plus exact original and translated buffers using `bind_external`; revoke via `unbind_external` before reuse/free/reload. Verify RAM readback, not content similarity. A later direct UI publication must not overwrite that generation's pointer. See [actual AOT UI consumer](../../../tests/test_native_ui_text.py) and [copied-dialogue helper fixture](../../../tests/test_native_external_dialogue.py). These exercise original instructions with controlled font/heap/cache state, not the presented frame.

## Layout and control grammar

### Common dialogue text body

The five-slot balloon draw loop (`0x13e9c0 → 0x13e8c0 → 0x13233c`) has a native glyph pass for bounded bank-0, left-aligned, unit-scale bodies. The text is the live slot copy, or the exact owned derived layout already published by the text overlay. The original draw loop still owns the reveal threshold, measured rows, `CR`, tint controls and the `1X` reset; admission excludes inline sprites, legacy ASCII and other controls that need a separate producer. Balloon chrome and speaker art are not part of the glyph pass.

Each visible glyph is captured with its original fixed16 position and colour before `0x131598` would look up a cache cell. The frame-owned journal replaces the original scratch glyph batch, so admitted draws do not preload the font bank or enter the nonempty `0x131c90` GIF writer. Once the original `0x10694c` chrome flush returns, one complete canvas goes to the shared native outline and compositor path. Hide stays in the original caller; a new invocation starts with an empty journal even if it reuses the same slot and pointer. A presentation repeat does not run this producer.

The [AOT CPU witness](../../../tests/test_native_ui_text.py) checks the original hide branch and continuation, exact glyph positions and colour against the guest writer, reveal/hide/slot reuse, disabled guest font/texture state, yielded flush, renderer refusal, and an actual copied Russian layout. The [Windows GDI witness](../../../tests/test_native_font_raster.py) separately verifies real 96px glyph pixels and metrics, one prepared face and no font-file opens or registration during uncached label lookups.

For a live regression check, run the Russian opening from an empty test card, DX12 Mailbox at QHD/125%, then compare distinct source ACKs around 179–192 and take separate captures of 180, 182 and 187. The cold label path held the EE thread in catalog/file/GDI calls (34/35 samples in source 180, `at1-early-ee-trace-player`); the untraced control `f49549995069` took 74.71 and 112.75 ms from 179 to 180. Preparing the face (`2b954990f882`, `at1-label-candidate-[1–3]`) reduced the same interval to 16.66–16.96 ms in three runs. All 11,059,200 RGB pixels in the three matching drawable captures were identical.

The remaining 185→186 spike was the first window HUD: queue item `kGifNative` occupied the render owner for 26.76 ms (`at1-label-ordered-message-proof`). Window HUD and PC menu now share a pipeline prepared at native surface attachment, never at canvas admission. In a second untraced A/B, the label-only control took 36.44–37.61 ms and `4357cdc97758` took 16.55–16.61 ms at 185→186; all 23 intervals in each of the three candidate windows 169–192 were below 18 ms. The same three captures matched RGB again. This is an opening-window regression check, not full-route acceptance. Measure source ACK intervals, not any same-numbered host timing column.

`AT1_NATIVE_TEXT_QUEUE_QA=1` tests a nonblocking path for these authored labels and dialogue bodies. The original bus carries an owned canvas ticket at the same position. It preserves the existing transfer check and falls back to synchronous submission when admission fails; it does not change legacy glyph/texture or window submissions. [`test_scene_transport.py`](../../../tests/test_scene_transport.py) checks relay order, stale layouts and saturation. On DX12 `perf-dae670b05a33` (`at1-owned-ink-*`), four captures (180, 182, 187, 193) matched RGB and both timing runs recorded all 42 source ACKs in 169–210. Maxima were 17.19 ms with the original route and 17.34 ms with the queue. That A/B did not reproduce the earlier render wait and does not show a timing improvement; the queue remains opt-in.

### Shared controls

- Ordinary generic UI keeps the game's character-count wrap and punctuation handling. In the common measurement owner, only the final line-array reduction `0x132d70..0x132e24` is replaced by [at1_text_layout::reduce](../../../native/at1_text_layout.hpp). It removes the trailing gap, supplies empty-line height and reduces widths/heights. At most 20 lines, admitted canonical RAM and sufficient original budget; otherwise unchanged AOT runs. Keep the original tail, registers, charge and end observer. [Differential fixture](../../../tests/test_native_text_layout.py).
- For story and admitted copied UI, [text_flow::plan](../../../native/at1_text_flow.hpp) takes immutable measured tokens, preserves all source bytes and inserts only whole `CR` tokens. Limits are independently 20 lines, 255 ordinary operations, 254 columns/line and 4096 bytes including terminator. Break long runs only between complete tokens; glue closing punctuation to its predecessor and opening brackets to their successor, including across blanks/zero-width controls. Keep compound `CS30` intact where admitted. A final ink-free blank can lose advance but not bytes or typewriter position. Reject an indivisible group that cannot fit; the caller also checks height and reparses before publication. [Flow tests](../../../tests/test_native_text_flow.py).
- `IMxx` is a sprite, not a glyph. The descriptor table at `0x58dfc8` supplies fixed-16 dimensions scaled by the local X/Y factors. `0x133488` measures; `0x13336c` draws via `0x114ccc`. Both add `floor(localWidth / D)` to the column at context+52 without touching the ordinary count at +48. At D352/100%, IM00/03/04 are 320×352 and add zero columns; IM07 is 1936×352 and adds five; IM08/09 are 176×352 and add zero. `SP20` adds **32 fixed units** to the pen, with neither count changed. Preserve the control bytes and order; prompt substitution is limited to [authenticated input prompts](../../../native/at1_input_prompts.cpp), not text rasterization.
- At Unicode boundaries the strict decoder rejects surrogates, overlong/truncated sequences and values above U+10FFFF. Invalid diagnostic bytes consume one byte so adjacent valid characters survive. Caption intake has its own 120-scalar, font and newline checks; valid Unicode is not proof of a glyph. [Decoder and consumer tests](../../../tests/test_native_utf8.py).

## Editing field labels, party-card names and stock System values

For the Windows PLAYER, create `native-labels.at1text` in the active
`user-data` folder next to `player-settings.ini`, save in UTF-8, then restart.
The file is optional; it applies with either locale and needs no text-package
rebuild. The first line is a version marker. Empty lines and lines starting with
`#` are ignored. Supply only rows you want to change:

```text
AT1-NATIVE-LABELS-1
# The first field-menu label (retail selection ID 4)
field.4=Новое меню
# The first actor table slot (slot 0, not the current party position)
actor.0=Имя
# System message reveal speed and shared Off/On values
system.instant=Сразу
system.character-by-character=По буквам
system.off=Выкл.
system.on=Вкл.
```

The allowed keys are `field.4` through `field.17` in the retail field-menu
label table order, and `actor.0` through `actor.7` from the original actor
name table. Actor names here affect the authenticated type-15 field/Items cards,
not battle, dialogue, status panels with a different owner, or saved identities.
The four `system.*` keys replace only the source-bound type-16 values in the
original System page. `system.off` and `system.on` affect every admitted use
of those shared values there. The message speed, toggle state, highlighting,
and the separate PC Settings page are unchanged.
The values are literal, single-line text (up to 21 characters; the actual
widget may be narrower). Keep the original visual fit; an edit that won't fit
or cannot produce visible ink in the bundled font uses the unedited native
label instead. Intentionally hidden values remain hidden; a renderer refusal
still does not retry or submit a second draw.
An invalid header, unknown or repeated key, or invalid value rejects the entire
file and logs the reason. A link or non-regular file is not loaded. Delete the file to restore the previous behavior.

The same admitted draw owner, native font, positioning, and colour rules
apply. The file does not change selectors, guest strings, packets, scene
geometry, or titles from other sources. `python3 tests/test_native_label_edits.py`
exercises startup lookup, strict parsing, the actual admitted native field/Items/System
draw owners and one-canvas submission via controlled font/memory boundaries.

## Field Items names (QA only)

The field Items screen at `0x2c4974` draws its inventory through `0x31adf4 →
0x142730 → 0x142338 → 0x116420 → 0x116588 → 0x13233c`. The names are type-15
widgets at row record 6 of the mode-3 list, not the numeric
type-20 quantity or the party-card actor label. The item producer
`0x31b044` publishes command 3 with the pointer returned by the original
item-name resolver. The native owner checks the saved callers, visible row,
live command, text-object pointer and bounded plain glyphs from the
pinned retail FontList. It leaves the command, selection and other rows'
draws unchanged. Text controls and a dirty retail font keep the original
path. Mode 4 has another numeric field and is not admitted. Native ink must
fit the original row without entering its adjacent quantity area (the original
right anchor minus 12 logical pixels per decimal digit).

The lane is disabled by default. For controlled live testing only, set
`AT1_NATIVE_INVENTORY_NAMES_QA=1`. It uses a synchronous renderer receipt
to keep the stock draw on refusal and flushes queued chrome first. This may
synchronize repeatedly in one frame; compare frametimes, scrolling, text
and draw order with the flag off before replacing it with a production
path. The CPU fixture does not establish Windows visual parity or speed.
