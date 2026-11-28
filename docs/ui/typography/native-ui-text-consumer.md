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

The instrumenter decodes the source-bound CP932 character identities once from the ELF; localized glyph codes come from the existing UI package. There is no retail glyph tile, cache key, or width lookup during these draws. Both scripts (including a mixed line) use the default private bundled face from `assets/fonts/profiles.json`. The native label outline provider measures a 96px tile and exact advance from that face, not from a scaled 24px bitmap. The Windows PLAYER prepares the exact private face on the EE owner before the game loop. That session pins the admitted bytes and owns its GDI context until the owner exits; loading the catalog, reading the font, and verifying GDI's selection no longer happen when a menu first needs a glyph. An uncached glyph still computes its original outline and advance, without reopening the TTF. Changes to the bundled label face take effect on the next launch; the separate 24px font API still revalidates mutable font inputs. The native text renderer in [at1_text_renderer.hpp](../../../native/at1_text_renderer.hpp) owns immutable glyph caching, layout and painting; it applies role metrics in logical pixels before rasterization:

| Role | Cell | Baseline below anchor | Alignment | Scissor |
| --- | ---: | ---: | --- | --- |
| Field menu item | 18 | 14 | Left pen | Original 640×448 source viewport |
| System setting value | 16 | 13 | Visible ink centered | Original 640×448 source viewport |
| Items target name | 18 | 14 | Left pen at card (+17,+9) | Original 192×94 card |

Whole runs are admitted against actual ink bounds; overflow does not shrink or clip a label. Pen positions, the live card dim tint, and fade reach the same native canvas painter. The 4× source coverage is independent of render percent; the existing host compositor takes logical coordinates and projects to the active extent once. This slice does not change the render-scale setting or renderer target selection.

Keep the original `0x10694c` flush of queued chrome before submission, including a yielded flush. A successful synchronous draw retires the original glyph packet. If the font, layout or renderer refuses, the original type-15/16 draw resumes with its arguments intact. Mode 5 (animated overlay), numeric glyphs, other name-table consumers and the stock System's sprite labels are outside this slice.

[Producer/consumer fixture](../../../tests/test_native_ui_text.py): actual AOT menu publication, text constructors and type-15/16 draw/unwind; JP, RU and mixed text; old bank pointers disabled on the admitted draws; original fade/tint, scissor, unchanged guest packet cursor on acceptance/refusal and foreign caller rejection. The same suite checks real TTF character coverage. The native font callback and packet flush are controlled on Linux; neither this fixture nor [offscreen shader tests](native-ui-render-slice.md#verification) establishes visual Windows PLAYER acceptance.

## Copied strings and external choices

A popup can reach measure/draw after original `strcpy`, with no ELF pointer left in the object. At delegated `0x13f2e8`, [copied_dialogue](../../../native/at1_ui_text.cpp) authenticates the original source in `s8`, one of five 480-byte slots, the copy at slot+244 (234-byte bound), text object at slot+64, retail GP, native ID and the original 112-byte frame/caller. It checks saved returns `13f3d8/13f408/13f438/13f4ac` and their source JAL. Retire the old derived slot before delegating. Only [present_external_dialogue](../../../native/at1_text_overlay.cpp) plans and publishes the translated layout; never write Russian into the retail copy buffer. Each reuse starts a fresh generation even if address and bytes repeat. Changes to native ID, selector or pointer expire it; unknown sources revoke it. Do not loosen the story wire grammar to admit copied-UI controls.

For EVD choices the source owner binds a generation plus exact original and translated buffers using `bind_external`; revoke via `unbind_external` before reuse/free/reload. Verify RAM readback, not content similarity. A later direct UI publication must not overwrite that generation's pointer. See [actual AOT UI consumer](../../../tests/test_native_ui_text.py) and [copied-dialogue helper fixture](../../../tests/test_native_external_dialogue.py). These exercise original instructions with controlled font/heap/cache state, not the presented frame.

## Balloon speaker names

The ordinary style-0 speaker uses the live name record at `0x417810`, selected TIM descriptor and dialogue-slot ID, not the party getter or a string match. For translated IDs 1–10 and 49, `at1_name_text::draw_high` intercepts `0x116588` before entering the old widget. It flushes preceding chrome via `0x10694c` (including budget resumption), then submits one 4× canvas through the same 96px outline face used by the field labels. Both the native raster and the translated refusal path center the **whole ink run** within the original 116×24 slot via the shared UI dock math. All eleven JP masks have centers within half a source pixel of that slot center. Keep the left/right slot selected by the balloon, the TIM-derived fill, one logical pixel of white outline and live fade; do not set the balloon width or move its tail.

Only a synchronous renderer receipt suppresses the translated name's previous eight outline batches plus fill. A refusal resumes the previous translated path; a foreign caller or absent translation keeps the original image. The AOT regression runs both paths with the real producer and compares the surrounding chrome/tail packets; Linux controls the outline source and final receipt. In a Windows PLAYER, follow the same left/right speaker through the field/Items card and the balloon, including fade, dialogue advance and slot reuse, in 4:3 and 16:9. Compare 1:1 PNG crops against the Japanese composition at matching presented sources. Check that `[at1-name]` reports native receipts and no compatibility layers for the admitted invocations; match actual displayed sources, not app present counts.

Opaque names using the bundled face now share the existing bounded EE label cache. Its key covers the decoded text, ink role, fixed-point origin, clip and tint; font initialization retires the entries. A hit reuses the completed 4× outline and fill without copying the canvas, but still requires the current synchronous receipt. Fades and external raster providers still use the ordinary painter. The [`speaker-ink` fixture](../../../tests/test_native_dialogue_ink.py) compares placement and RGBA with that uncached path, including edits and a font rebind. On the WSL CPU fixture (600 warm prepares of one name, GCC `-O2`), the `speaker-bench` scenario went from 0.50–0.84 ms to below 0.1 µs per prepare; it excludes submission and is not a PLAYER frame-time result.

This receipt is on the critical path in the Windows RU route. In `at1-main-ee-20709-8f573e94b8df4a89a5b67ee0489938f2/kept/out/public-probe.zip`, **23.697 ms** of the **27.691 ms** gap 20708→20709 elapsed before the next source enqueue. Eleven of twelve EE samples at 20709 were blocked in `draw_high → submit_native_ui → WaitOnAddress`, spread over 20 ms. Five earlier 64 KiB GIF messages each took over 2 ms on the render owner; their 11.957 ms are part of the same timeline, not an additional EE cost. Seal took 0.988 ms and native `Present` 0.171 ms. Move the render decision with its exact translated fallback in the ordered stream; do not switch the speaker to fire-and-forget `queue_ink`, which cannot replay the refused translated draw. Sampled wait is established; the cost of individual writes inside the preceding GIF messages is not.

## Layout and control grammar

### Common dialogue text body

For bound translated dialogue, the 4× body consumes the same selected
`text_font_profile` (including private font override and metrics) as the
24px text adapter. This does not change the face for menus, speaker labels, or
original dialogue. Identical profiles share the native text renderer’s label
cache; different faces have separate glyph owners and are prepared separately
on the EE owner before the first draw. A translated
run containing a stock glyph, or one whose selected outline cannot be drawn,
keeps the normal translated tile path. The original glyphs in mixed runs are
not reconstructed with the Cyrillic typeface. None of this localizes captions
that never reach the translated dialogue owner.

The five-slot balloon draw loop (`0x13e9c0 → 0x13e8c0 → 0x13233c`) has a native glyph pass for bounded bank-0, left-aligned, unit-scale bodies. The text is the live slot copy, or the exact owned derived layout already published by the text overlay. The original draw loop still owns the reveal threshold, measured rows, `CR`, tint controls and the `1X` reset; admission excludes inline sprites, legacy ASCII and other controls that need a separate producer. Balloon chrome and speaker art are not part of the glyph pass.

For translated private glyphs in an immutable internal font, the [text owner](../../../native/at1_ui_text.cpp) can reuse successful token admission in the same slot. It compares the live admitted byte prefix through its terminator and invalidates the proof when the font is prepared again. This is not a retained dialogue frame: the live slot, layout, reveal, scene position and draw receipt still have to match their own checks. Stock/mixed glyphs and external raster providers keep the original token scan.

Each visible glyph is captured with its original fixed16 position and colour before `0x131598` would look up a cache cell. The frame-owned journal replaces the original scratch glyph batch, so accepted native draws do not preload the font bank or enter the nonempty `0x131c90` GIF writer. Once the original `0x10694c` chrome flush returns, one complete canvas goes to the shared native outline and compositor path. Only a synchronous render receipt retires the original draw. A font or renderer refusal re-enters the pinned text preparation inside the same AOT frame, before the original font preload. The translation/prompt scope and outer balloon draw are not restarted. The saved opacity and remaining fade ticks are restored before the stock pass, so refusal does not advance the fade twice. Hide stays in the original caller; a new invocation starts with an empty journal even if it reuses the same slot and pointer. A presentation repeat does not run this producer.

The shared canvas admits the complete **640×448 source viewport**. Its capacity
must not inherit the PC Settings page's 432×268 layout: wide or tall dialogue
ink can legitimately exceed that page after the original glyphs have been
retired. The page keeps its own layout; dialogue coverage, stream validation
and GPU payload storage share the source-viewport bound. At density 4 the
maximum dense payload is 4,587,520 words. A payload too large for the bounded
bus keeps the existing synchronous submission path.

The [dialogue ink component fixture](../../../tests/test_native_dialogue_ink.py)
executes the production admission, glyph journal and painter with controlled
RAM, font and submission boundaries. It covers wide, tall and full-source
ink, plus restoring the RAM journal mid-draw and resuming through a yielded
chrome flush. Do not add host-only continuation state that a RAM restore
cannot reconstruct. This fixture runs no retail AOT, GDI or GPU.

The body painter integrates 96px outline coverage into its 4× canvas over
each sample's exact footprint in the live fixed16 cell. A normal 22px cell
has 88 samples per axis; the old centre lookup skipped entire outline rows
and columns. The fixture compares every sample of a fine cross against an
area oracle at 22px, fractional anchors, unequal axes and unity. This does
not change the original pen advance, wrapping, reveal counter or fade.

Admission keeps the unmeasured `CR` row-metric writer on the original path: it must not publish its arrays twice during recovery. Entire bodies with inline icons, Hymmnos or other unsupported controls also retain the old raster. For the next migration, use one shaped line plan for measuring and drawing the confirmed type-16 body. Preserve reveal, slot replacement, and hard line breaks; an apparent `CR` inserted inside a protected `#1…` ASCII run is not a break. Type-17 is known for centered System values, not for all five-slot bodies; don't include it by relaxing the type check.

The [AOT CPU witness](../../../tests/test_native_ui_text.py) checks the original hide branch and continuation, exact glyph positions and colour against the guest writer, reveal/hide/slot reuse, disabled guest font/texture state, yielded flush, renderer refusal, and an actual copied Russian layout. The [Windows GDI witness](../../../tests/test_native_font_raster.py) separately verifies real 96px glyph pixels and metrics, one prepared face and no font-file opens or registration during uncached label lookups.

[`test_native_dialogue_recovery.py`](../../../tests/test_native_dialogue_recovery.py) runs the production text/UI transforms and real retail AOT without the historical private catalogs. With `AT1_GENERATED` pointing to raw production AOT and `AT1_ELF` to its exact ELF, it compares complete stock glyph packets and text-object bytes across renderer/font refusal, colour/newline/reset controls, both fade directions, queued chrome and yielded flush. Two cases preempt both native capture and stock replay with bounded instruction budgets. Accepted native draws still run with the guest font bank disabled; the next body can return to the native path after a refusal. These are CPU/transport checks with controlled font and render boundaries, not Windows visual acceptance.

For a live regression check, run the Russian opening from an empty test card, DX12 Mailbox at QHD/125%, then compare distinct source ACKs around 179–192 and take separate captures of 180, 182 and 187. The cold label path held the EE thread in catalog/file/GDI calls (34/35 samples in source 180, `at1-early-ee-trace-player`); the untraced control `f49549995069` took 74.71 and 112.75 ms from 179 to 180. Preparing the face (`2b954990f882`, `at1-label-candidate-[1–3]`) reduced the same interval to 16.66–16.96 ms in three runs. All 11,059,200 RGB pixels in the three matching drawable captures were identical.

The remaining 185→186 spike was the first window HUD: queue item `kGifNative` occupied the render owner for 26.76 ms (`at1-label-ordered-message-proof`). Window HUD and PC menu now share a pipeline prepared at native surface attachment, never at canvas admission. In a second untraced A/B, the label-only control took 36.44–37.61 ms and `4357cdc97758` took 16.55–16.61 ms at 185→186; all 23 intervals in each of the three candidate windows 169–192 were below 18 ms. The same three captures matched RGB again. This is an opening-window regression check, not full-route acceptance. Measure source ACK intervals, not any same-numbered host timing column.

A dialogue body uses the same **render receipt** contract as a field/System/Items label. The former asynchronous ink queue could acknowledge enqueueing and later discard a refused target, after the guest glyphs had already been suppressed. The receipt waits for the render owner's admission; it does not add a GPU-idle wait or change the batch budget. Its synchronization cost still needs the same Windows source-ACK comparison. In the earlier DX12 queue experiment (`at1-owned-ink-*`), four captures (180, 182, 187, 193) matched RGB; both runs delivered 42/42 source ACKs and maxima were 17.19/17.34 ms. That experiment did not establish a frame-time gain.

#### Визуальная регрессия: кристалл и люк после первого боя

- `Event/1.evd:dialogue/145` — Шурелия, «Говорят, он находится на парящем материке Крылья Хоруса, на несколько тысяч стонов ниже нас». На старом H.264 (25 ноября, 02:45:45, 07:14) видны четыре строки. Кроп без ресайза сохраняет пиксели декодированного видео, но не восстанавливает lossless drawable. Для установления причины сравнивать полную реплику до подтверждения и соседние `144`/`146` в исходных `present_*.png`: тонкие штрихи, контраст, стабильность строк и рамки на соседних source кадрах. Не считать проверку CPU-дискретизации доказательством устранения всей видимой мягкости.
- `Event/1.evd:dialogue/159` — Лайнер, «А вы, госпожа Шурелия…». В той же записи около 07:30.30–07:30.45 видно только «А»; около 07:30.50 в той же рамке уже вся реплика. В оригинале `シュレリア様は…`, без команды разрыва или задержки внутри строки. Это не отдельная однобуквенная страница. Проверить 0/1/полное раскрытие **без подтверждения после открытия**, затем подтвердить и получить `160` («Я… администратор.»). Отдельно повторить с «Сразу» вместо «По буквам». Не ускорять анимацию и не менять перевод, чтобы скрыть первый глиф.
- Для проверки скачка имени сравнивать края текста относительно **той же рамки**, а не относительно экрана: `144 → 145` (Шурелия, окно меняет размер), `158 → 159` (Лайнер у люка), правая подпись Шурелии у люка `147 → 149`. Фиксировать ID, сторону, ширину и позицию бокса и фактический native/compat путь. Старый клип `158 → 159` не показывает самостоятельного скачка имени; CPU-аудит нашёл одинаковый якорь в двух путях, но растровые границы разных шрифтов могут не совпасть.

Старт: [холодный маршрут](../../testing/qa-ru-nemo-route.md#штатный-холодный-старт-бой--ролик--диалог), `at1-decor-release-postbattle-75a59b38a49a4a17be4a3b3ce9d11a33/kept/out/opening-qa.zip`, `request.json:argv`, `--press=…`. Свидетель `47940` — ранняя реплика Шурелии. Дополнительные ○ по 6 тиков с 48000 каждые 180 тиков приводят к `/145` на 54760 (набор) и 54940 (четыре строки); 55120 уже следующая реплика. Это не привязка секунд MP4 к EE.

На том же вводе в RU 16:9/125%, Windows DX12, `dd796ed4…` (`at1-fix15-wall-text-control-6b09e68eb1224bbfa28220c35fd84dca`) и `cdee24c9…` (`at1-fix15-elma-postbattle-visual-0dd7bdf313804043baca5b3f38efc9f6`) различаются только внутри области букв на всех трёх совпадающих source-кадрах. На 54940 изменены 35 227 RGB-пикселей в `(903,1056)–(1650,1334)`; рамка, имя, фон и переносы совпадают. Независимый просмотр PNG 1:1 подтвердил более плавные края штрихов без потери читаемости. Это проверка русской реплики `/145`, не сравнение с японским шрифтом и не проверка якоря для всех имён.

### Shared controls

- Plain source-bound multiline direct UI uses the common measured flow, with the stock text object's nominal column width and occupied source rows as a conservative aperture. Both measure and draw use the same cached immutable fit, with explicit CR and per-glyph advances; no source-ID list or translated-word special cases. It first tries the authored glyph size and row pitch, using actual measured ink and advances. For fully revealed plain static bodies only, a complete balanced whole-word fit may use the largest square cell from 95/90/85/80/75% of authored size (not below 12px); the original pitch, width and stock row capacity never change. This addresses Russian item descriptions that otherwise revert to Japanese, without granting any unrelated widget extra panel height. Partial reveal retains the original style, and the cached plans distinguish these roles. The source-bound Skill descriptions have a separate common role profile described below. The exact scoped scratch is carved out of the existing checked shared heap, restored on unwind, and never escapes an active measure/draw frame. Unsupported grammar, centered or non-unit-scale text, dynamic external choices and the separate Help producer are not generalized by guessing geometry. If the admitted run cannot fit, retain the original string rather than paint an overflowing translation. The actual surrounding panel's rectangle must be supplied by its owner when it differs from the conservative stock envelope. This is not a blanket migration of sprite captions, numeric fields or every retail text producer.
- Other generic UI keeps the game's character-count wrap and punctuation handling. In the common measurement owner, only the final line-array reduction `0x132d70..0x132e24` is replaced by [at1_text_layout::reduce](../../../native/at1_text_layout.hpp). It removes the trailing gap, supplies empty-line height and reduces widths/heights. At most 20 lines, admitted canonical RAM and sufficient original budget; otherwise unchanged AOT runs. Keep the original tail, registers, charge and end observer. [Differential fixture](../../../tests/test_native_text_layout.py).
- For story and admitted copied UI, [text_flow::plan](../../../native/at1_text_flow.hpp) takes immutable measured tokens, preserves all source bytes and inserts only whole `CR` tokens. Limits are independently 20 lines, 255 ordinary operations, 254 columns/line and 4096 bytes including terminator. Break long runs only between complete tokens; glue closing punctuation to its predecessor and opening brackets to their successor, including across blanks/zero-width controls. Fully revealed static panels can opt into the readable policy: evaluate feasible row counts under the panel's fixed row budget, prefer phrase and sentence boundaries and avoid isolated trailing words. Grouped decimal numbers and short Russian linking words remain indivisible. Keep compound `CS30` intact where admitted. A final ink-free blank can lose advance but not bytes or typewriter position. Reject an indivisible group that cannot fit; the caller also checks height and reparses before publication. [Flow tests](../../../tests/test_native_text_flow.py).
- `IMxx` is a sprite, not a glyph. The descriptor table at `0x58dfc8` supplies fixed-16 dimensions scaled by the local X/Y factors. `0x133488` measures; `0x13336c` draws via `0x114ccc`. Both add `floor(localWidth / D)` to the column at context+52 without touching the ordinary count at +48. At D352/100%, IM00/03/04 are 320×352 and add zero columns; IM07 is 1936×352 and adds five; IM08/09 are 176×352 and add zero. `SP20` adds **32 fixed units** to the pen, with neither count changed. Preserve the control bytes and order; prompt substitution is limited to [authenticated input prompts](../../../native/at1_input_prompts.cpp), not text rasterization.
- At Unicode boundaries the strict decoder rejects surrogates, overlong/truncated sequences and values above U+10FFFF. Invalid diagnostic bytes consume one byte so adjacent valid characters survive. Caption intake has its own 120-scalar, font and newline checks; valid Unicode is not proof of a glyph. [Decoder and consumer tests](../../../tests/test_native_utf8.py).

## Editing field labels, party-card names and stock System values

For the Windows PLAYER, create `native-labels.at1text` in the active
`user-data` folder next to `player-settings.ini`, save in UTF-8, then restart.
The file is optional and needs no text-package rebuild. Field, actor and stock
System overrides work in either locale. The first line is a version marker. Empty lines and lines starting with
`#` are ignored. Supply only rows you want to change:

```text
AT1-NATIVE-LABELS-1
# The first field-menu label (retail selection ID 4)
field.4=Новое меню
# The first actor table slot (slot 0, not the current party position)
actor.0=Имя
# The first balloon name image (speaker ID 1, not an actor table slot)
speaker.1=Герой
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
`speaker.1` through `speaker.10` and `speaker.49` instead override an already
translated ordinary balloon caption while the Russian UI package is active.
They do not change the speaker image ID, the character identity, or the dialogue body.
The four `system.*` keys replace only the source-bound type-16 values in the
original System page. `system.off` and `system.on` affect every admitted use
of those shared values there. The message speed, toggle state, highlighting,
and the separate PC Settings page are unchanged.
The values are literal, single-line text (up to 21 characters; the actual
widget may be narrower). Keep the original visual fit; an edit that won't fit
or cannot produce visible ink in the bundled font uses the unedited native
label instead. Intentionally hidden values remain hidden; a renderer refusal
leaves the original draw responsible for the label.
An invalid header, unknown or repeated key, or invalid value rejects the entire
file and logs the reason. A link or non-regular file is not loaded. Delete the file to restore the previous behavior.

The same admitted draw owner, native font, positioning, and colour rules
apply. The file does not change selectors, guest strings, packets, scene
geometry, or titles from other sources. `python3 tests/test_native_label_edits.py`
exercises startup lookup, strict parsing, the actual admitted native field/Items/System
draw owners and one-canvas submission via controlled font/memory boundaries.

## Field Items names

The field Items screen at `0x2c4974` draws its inventory through `0x31adf4 →
0x142730 → 0x142338 → 0x116420 → 0x116588 → 0x13233c`. The names are type-15
widgets at row record 6 of the mode-3 list, not the numeric
type-20 quantity or the party-card actor label. The item producer
`0x31b044` publishes command 3 with the pointer returned by the original
item-name resolver. The native owner checks the saved callers, visible row,
live command, text-object pointer and bounded plain glyphs from the
pinned retail FontList. Mode 3 has five eight-byte commands per row. The type-20
quantity's `+16` is the decimal value; `+20` is its packed tint, not another
number. The empty-tab `（なし）` row has no quantity command and deliberately uses
the original draw. It leaves the command, selection and other rows'
draws unchanged. Text controls and a dirty retail font keep the original
path. Mode 4 has another numeric field and is not admitted. Native ink must
fit the original row without entering its adjacent quantity area (the original
right anchor minus 12 logical pixels per decimal digit).

For a literal item name the original draw advances by the object's fixed
18-pixel cell (`0x1321b4..0x1321fc`), not the outline font's proportional advance.
Use the original pen step and retain the native outline within each cell. This
rule does not apply to the editable field labels or the rest of the menu.

The ordinary PLAYER uses this lane without a QA switch. It flushes queued
chrome first and only suppresses the stock draw on a synchronous renderer
receipt. Quantities, scrolling and the selection remain game-owned. Compare
frame times on populated lists; admission can synchronize more than once per frame.

For a populated in-game control, take the purple Upgrade crystal (`アップグレイド`)
from the chest beyond the first Viola Forest save and open its Items tab. On the
matched Windows route, inspect frame 13690 and require the actual successful
draw in `native.log`: `native Items name drawn: source=009b71b8 row=0 commands=5`.
The original level icon and `1` quantity must match without including the name
in the comparison; after cancel, compare field frames 14000 and 14100. A visually
correct row with no draw receipt can just be the original renderer. The `field.4` edit
changes the field menu entry, **not** that crystal's name.

At QHD/125%, the bright ink of the seven-character crystal label measured
367 pixels across in the stock drawable, 303 with proportional advance, and
357 with the restored retail cell on `ef4c24787454`. The native outline is
different; the icon, quantity and both return-to-field frames matched RGB.
Lossless pair: `at1-main-items-retail-advance-play-09b26501fb8647b29544ae466e1fb354/kept/out/items-1to1.png`.

Two separate layout faults are visible with the Russian Nemo UI package on
the **stock** Items card. Do not fix them by shrinking the inventory name:
`ui/cstr/0092e138` (`装備【武器】`) overruns the quantity from the category field
on the adjacent equipment card; `ui/cstr/0084e440` (`品質`) reaches the original
quality stars. For the latter, the caption begins at logical X=10, and the
first star at X=48. Verify all uses of a shared translation, or constrain the
change to the card's own label layout; leave the icon and number anchors alone.


### Field Items descriptions

The details panel is not the inventory row or the adjacent equipment category. `0x2c5d60 → 0x2d8b70` resolves the selected item and writes the original description pointer at `0x421ec0+24`. Red Stone (item 63) and Hymn Brooch (item 49) resolve to `0x9c42d8` and `0x9c4f98` respectively. The mode-0 field Items draw (`0x2c4980 → 0x2c5ae4 → 0x11e3d4 → 0x11e444 → 0x119060 → 0x1163b0 → 0x116588 → 0x13233c`) owns the original four rows, even when the Japanese description uses fewer. The type-15 constructor gets the default 18px square cell (`descriptor+20=0`); 13 columns and 4px gap give a **234×88** layout at card-relative `(24,151)`. Its fifth line would cross the next text field at y=243. Require the exact live template, caller chain, source and stock style before giving the measured run its four rows. Do not borrow this capacity for a different preview or use the Skill excerpt for Items. An unfit complete run retains the Japanese source; scaling never changes the card, line pitch or glyph aspect.

### Illustrated Help pages

The 27 November recording shows character-count wrapping in the illustrated Help pages (roughly 42–46s), including several broken Russian words. The original paper starts text at `(24,39)` and places the 256px image at y=178. Ordinary/CR-only illustrated pages use the same cold immutable pool and measured glyph advances as plain Help; reserve 252×136 logical pixels including the right margin and 3px artwork separation. Choose the largest admitted square Help style and use the readable paragraph policy under the real row budget, preserving protected phrase joins whenever possible. The producer seam `0x1171bc` is **before** the final `(x,y)` stores. It skips the legacy measurement retries when a cold plan exists, leaving the constructed object unchanged. At `0x13233c`, check the final origin and exact Help owner, then install the derived pointer, cell, line gap and explicit CR plan in one draw scope. Unwind restores the stock fields and all row metrics. Inline images and alternate controls keep their existing bounded measuring route. The retail AOT fixture checks all eligible illustrated pages, glyph order, the four recorded source rows and the untouched artwork rectangles; invisible blank quads still count as glyph operations, not ink. Windows PLAYER comparison remains required.

### Skill descriptions: one family profile, complete Russian first

In the 27.11 recording, the right Skill card has four rows of nine stock cells. Its visible Japanese Impulse body matches the hashed catalogue row at file offset `008a3600` (31 CP932 glyphs); the recording uses the earlier 85-character Russian target. `008a35f0` is the title, not the body. The cost/type label and number use separate widgets, not this description role.

The 35 exact description offsets identify a semantic family. On the battle Skill card, `0x1cf51c → 0x32a010` obtains the description through `0x183e3c` and publishes it in descriptor `0x436110`. Admission binds that descriptor, the source pointer, the saved draw chain and the original full-reveal geometry: nine columns, 18 px square cell, 6 px gap, four rows starting at y=83. A short Japanese description does not reduce this fixed card capacity. Unrelated uses cannot borrow the card's four rows. Evaluate the same six isotropic styles (100,95,90,85,80,75% of authored cell) on the installed family. Choose the largest shared style covering at least 95% of all completely feasible descriptions; only an exceptional body that cannot fit may try the smaller styles, still with the full translation. This avoids one unusually long entry shrinking every Skill selection. Use the shared isotropic cell scale and compensate the gap to preserve the authored pitch; center the reduced cell within its original row at draw and restore its origin on unwind. This preserves glyph proportions and the card's etched guides for every admitted Skill description. The common style is geometry/corpus-bound, independent of selection order; exceptional overflow is fitted only after the common profile fails. Full runs and excerpts use the same readable phrase planner and actual row budget. A description that still cannot fit may show a visibly marked Russian word-boundary excerpt; the complete authored translation remains immutable. No excerpt for partial reveal, dynamic choices, stateful controls or numeric labels. Refusals report source and geometry once per row.

Only the authenticated card draw may shorten a description. At a truncation boundary, space-separated digit groups such as `250 000` stay whole; falling back to a shorter prefix must not show `250…`. The retail source fixture verifies the exact catalogue/compiled rows; the AOT UI fixture checks full Impulse text, an oversized edit, common width, square cell and unchanged card pitch, measure/draw and scope restoration using controlled font metrics. The draw also exercises the card aperture with a two-row source and rejects a mismatched ancestor. Windows PLAYER acceptance is still required.

### Generic centered single-line widget titles

The next recording (around 25s) shows a common Skill body at the 75% cell and large unused horizontal space: a catalogue outlier drove the whole family's font. The measured style now retains a larger common font and only individually overflowing rows receive the compact alternative. The four authored row guides and origin are unchanged. At about 80s, the White Armor preview title starts outside the card on the left. This is the same fixed-count centering/proportional advance mismatch as attack captions: retail 0x1325d0 centers by `count*D/2` while 0x1321d4 advances translated glyphs by their measured ink steps. For the exact unmeasured, plain, full-reveal, unit-scale style-1 type-15/16 widget consumer, use the actual glyph-run bound (last full cell plus earlier advances) to compensate the anchor before the original draw. Restore pointer and anchor at the same unwind. A premeasured row, a foreign descriptor, partial reveal, controls or altered geometry keeps its former path. Attack plates retain their specialized producer/consumer proof. Controlled CPU and retail AOT centering fixtures verify both axes of this contract; the armor card itself still requires a matching Windows replay. A visually blank description in this equipment preview is not evidence of a refused text draw without the original producer; don't fabricate text or make unrelated panels borrow its space.

### Skill-cost label source investigation

`tools/inspect_ui_consumer.py --offset 0084e7a8` finds both copies of `消費ＨＰ`. The descriptor's default pointer at `0x4361b8` names `0084e7a8`, already translated. The Skill-card constructor instead writes the duplicate `009622e0` to the same slot at `0x32a16c`; its other branches set `009622c0` (automatic activation) and `009622d0` (recovery). `0x32a174 → 0x184108` reads the numeric cost into the next widget; `0x32a190 → 0x119060 → 0x1163b0` draws the list rooted at `0x435f90`. The campaign catalogue now contains all three exact source copies. The narrower `Цена HP` leaves room for the numeric value at the original anchor, unlike `Расход HP` in this widget. The fixture verifies the retail stores, draw call, compiled targets and the bundled font's width; this is not a Windows screenshot.

The scanner accepts a low-half instruction in a jump/call delay slot, but does not pair a high half in that slot with code after the transfer. No static match does not rule out a consumer: the Impulse body is loaded via an indexed table, whose base is outside the scanner's near-field window.


### Follow-up 27.11: preserve glyph proportions in compact Skill descriptions

The subsequent recording at 1:10 shows the full Russian Impulse description and translated HP label inside the four rules, but the font is visibly narrow. The earlier role-width policy reduced only the horizontal glyph cell while retaining the 18px vertical cell. The shared family scale now scales both axes proportionally, using the same coverage score and word planner. Increase the gap by the lost cell height to retain the original 24px pitch and center the smaller cell inside its original row during draw; restore the original Y and both cells at unwind. The input, full translation, anchors of other widgets, and four-row aperture are unchanged. This intentionally trades some absolute glyph height for correct proportions rather than editing the text or squeezing individual words. AOT and pure planner assertions check aspect, pitch, source content and scope restoration. Live legibility still requires the matching PLAYER build.


The same recording also shows greedy wrap stranding the word “ветром.” on the fourth line, with “Ударная” separated from “волна”. For plain Skill descriptions the common planner now has a readable paragraph policy: compare all feasible row counts in the actual aperture, scoring squared unused width across every row, including the final row. Prefer sentence boundaries and avoid short single-word rows; Russian short linking words and grouped decimal numbers stay attached, and only actual existing hyphens permit a compound-word break. No invented hyphenation, source edits or changes to the authored CR tokens. Inkless trailing spaces retain their bytes and operation slots but have zero line-end advance. The full-text score, the immutable draw/measure plan and marked excerpts use exactly the same policy. The same optimizer now serves bounded full-reveal static direct UI and illustrated Help pages. Typewriter/dialogue, unsupported controls and unrelated numeric or centered fields keep their previous behavior. The pure planner regression includes the full reported Impulse text with controlled metrics; the actual AOT Skill fixture checks the Russian connector and absence of a single-word last row. This is not proof of the precise Windows GDI line breaks.


### Semantic grouping instead of typographic guesswork

A balanced line is not necessarily a coherent phrase. The static UI authoring path accepts Unicode U+00A0 (nonbreaking space) between words of plain text. Its private AT1UI01 wire marker F0A2 is checked against the exact retail FontList, consumed by the static package loader, and normalized to F040 plus a source-offset join constraint before any guest publication. The font atlas and glyph operations are unchanged. The shared flow planner respects this constraint across whitespace, including in the excerpt boundary. Ordinary spaces remain legal break opportunities; no new CR is authored and source control partitions/hashes are preserved. Existing typewriter/dialogue and old packages are unaffected. This is authoring metadata, not per-skill geometry or a list of Russian phrases in the renderer. New packages using F0A2 require the updated UI consumer.

The 35 Skill-description rows have been reviewed against the previous authored Russian text: remove redundant phrasing where practical and use nonbreaking spaces for damage classes, connected words, and quantities. Impulse now reads “Резкий удар мечом сверху. Ударная волна: средний физический урон и урон ветром.” with short damage-term groups rather than long chains or forced line breaks. Wording changes preserve the previous localization's mechanics; this is not a new independent translation of all 35 Japanese source strings. Actual Windows glyph metrics and resulting line counts still need live acceptance.


Semantic hints must not reduce coverage. The actual card passes its four-row budget to the same paragraph optimizer; all paragraphs share that budget, including authored CR. The planner evaluates every feasible row count instead of greedily insisting on the fewest rows. A complete strict layout is attempted first. Only if it does not fit, an explicitly flexible static-description attempt can break the minimum number of authored semantic joins within the existing row budget. It cannot break a word, a grouped number or a short linking word from its following word. Full content wins over an excerpt; family sizing chooses the largest profile covering at least 95% of feasible complete runs. Each actual fit keeps all optional author groups first and relaxes only those needed to retain complete content. The authoring groups were shortened after a substitute-font preflight to avoid making entire long adjective chains mandatory. The portable test feeds all 35 actual catalogue descriptions and the bundled default TTF's per-glyph FreeType estimates into the production C++ planner, requiring full content in at most four rows. Windows GDI may differ and remains a live acceptance gate.
