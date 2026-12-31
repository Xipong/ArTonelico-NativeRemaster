# Source-bound UI text

[.at1ui](../../../localization/RU_OPENING.md) translates authenticated retail ELF strings. [.at1ru](../../../localization/EDITABLE_DIALOGUE.md) supplies story and choices. Painted strings use [texture captions](battle-typography-source-boundaries.md). PC Settings uses its own [view model](../settings/native-pc-settings-model.md).

## Native text command ownership

The authorized producer transfers positioned glyph instances and a target lease to the ordered render queue. Chrome, glyphs and captions retain source order. The render owner uploads immutable alpha4 tiles on cache misses, then integrates 4× source coverage in Canvas mode 9. Opacity, source paint and the speaker halo are draw parameters. The EE can continue after publishing. A rejected mandatory request fails the run.

Cache keys include decoded text, ink role, cell metrics, fractional pen phase and font generation. Each draw uses live origin, opacity and clipping. Positive and negative glyph lookups both have bounded eviction. A font rebind retires cache admission. Queued instructions retain their immutable leases. [CPU parity and opacity coverage](../../../tests/ui/test_native_dialogue_ink.py) · [Offscreen shader tests](native-ui-render-slice.md#verification)

## Direct strings and their owners

[catalog.cpp](../../../native/ui/text/catalog.cpp) verifies the retail ELF, maps one PT_LOAD file span and checks the NUL-inclusive bytes against guest RAM. The [UI plan](../../../tools/native_ui_plan.py) reads instruction events and ordering from the [binding](../../../config/game-bindings/slps-25604-ui.json); the translator emits their calls and continuations with the decoded instructions. The opening .at1ui includes 264 records. 263 are direct candidates. The opening workbook carries the format at `0092e128` without all six operands. The campaign supplies them. In Field Items, `0x2c58fc` formats the use category into the current card's buffer for the centered Type 16 label. The [text fixture](../../../tests/ui/reward_and_rest_text_cpu.cpp) follows this call for all 72 consumables and checks that a mismatched caller or a card with a stale item ID keeps the original text. The four salon price templates use their own [price capture](../../../tests/salon_price_cpu.cpp).

| Source | Admission and effect |
|---|---|
| Field menu | Table 0x890b40 has 14 pointer/ID pairs. 0x2bf1d0 builds the items. 0x11e274 → 0x11e0ec → 0x11e16c stores widget+24. 0x116510 constructs the type-15 object |
| Actor table | 0x185120 returns a pointer from 0x6f2028 for index < 8. The caller proof determines the admitted draw |
| Save/Load location | Metadata selects from 0x844418. Both animated type-15 templates fit the location before the play-time caption at 0x12d638. The type-20 hour field dispatches through 0x985848 to 0x12d67c. The time caption ends before its **left edge**, measured from the right anchor minus all digit widths. The 0x12c320 glyph call positions translated text with the selected font’s advances and reserves a full final quad. Long labels can occupy two lines in the 18 px row. Source text, numeric formatting, record count, paint, depth and carousel transform stay with the original producers. The stock Japanese path also fits oversized area names; observe-only mode remains unchanged. [Original consumer test](../../../tests/ui/test_save_slot_location.py) |
| Generic measure/draw | At 0x132af0 (a0) or 0x13233c (a1), verify GP, pointer, bytes, font, scope and capacity. Substitute the pointer and restore it before 0x132e34/0x1324fc. Preserve reveal and selection. Threshold observer is 0x132c0c |

Configure the [UI API](../../../native/at1_ui_text.hpp) after story/core and before boot or first allocation, using the same profile. Prewarm the 161 supported scalars (66 Russian, 95 printable ASCII). An empty package disables UI. Present mode reserves immutable spans in the shared guest allocation. The core owns metrics and glyph-cache fills. Active scopes survive budget yields by frame, object and target. Published-pointer drift fails the run. Restore/reset admission checks state_requires_cold_boot. Memory-card saves use the retail format.

## Native menu labels and Items target names

draw_menu_label verifies the original caller chain, object and source bytes for 0x13233c. The Items target uses actor pointer from 0x185120(card+112) stored at card+332, descriptor card+308, template 0x418230 and return 0x2c09b8. The valid roles use the private default face in assets/fonts/profiles.json. Windows prepares the GDI owner before boot, pins the TTF and renders 96px outlines with measured advances. [Layout and painter](../../../native/at1_text_renderer.hpp)

| Role | Cell and baseline offset | Alignment and clip |
|---|---|---|
| 14 field menu items, type 15 | 18 px, +14 | Left. The shared translated action widget fits the live plate and keeps the original action ID across optional rows |
| Town destinations, type 16 | Up to 18 px, centered in a 20 px cell | Separate retail anchors for the face (+95,+4) and shadow (+97,+6). The same 180×24 px ink budget applies to both passes |
| Four stock System values, type 16 | 16 px, +13 | Visible ink centered, original 640×448 viewport |
| Items target name, mode 0/type 15 | 18 px, +14 | Left at card (+17,+9), 192×94 card |

Check the whole run against live ink bounds, then publish after native chrome and take the continuation once. Numeric glyphs, mode 5 and other actor-table consumers keep their own producers. [Retail UI fixture](../../../tests/test_native_ui_text.py) · [Font source](../../../tests/rendering/geometry/test_native_font_source.py) · [Windows GDI](../../../tests/test_native_font_raster.py)

## Copied strings and external choices

[0x13f2e8](../../../native/ui/text/dialogue.cpp) proves the original source in s8, retail GP and native ID, one of five 480-byte slots, copy at slot+244 (234 bytes), object at slot+64 and the saved caller/frame. Verify returns 13f3d8/13f408/13f438/13f4ac and the source JAL. Retire the prior generation before reuse. [present_external_dialogue](../../../native/at1_text_overlay.cpp) publishes layout outside the retail copy buffer.

The six installation lessons read their own ELF strings from the tables at `0x8bdb38`. The item procurement menu at `0x896f10` mixes direct pointers, four quantity templates and two item receipts. The [copy handler](../../../native/ui/text/composed.cpp) accepts a quantity only when the saved caller, format pointer, decimal buffer and original expanded offer agree. The [retail text fixture](../../../tests/ui/reward_and_rest_text_cpu.cpp) follows the selection and formatter into the popup and checks both languages, including rejection of an impossible count.

After a level change, `0x30894c` builds a skill list on the stack. The first entry and each continuation have separate templates. Mode 11 then shows the list with the actor name from the result buffer. Match the live actor, level, skill records, original list and completed message before publishing the translated layout. A stale record leaves the retail copy intact.

EVD choices use bind_external with a generation and exact original/translated buffers, then unbind_external before reuse, free or reload. Preserving that generation's live pointer is required across later direct UI publications. At 0x18be60 a live plain translated choice longer than 27 cells can drive the right-anchored menu off screen. Measure that row with the type-15 advances and reserve its final full quad. The retail maximum feeds both the anchor and all three frame widths of every row. [Selector geometry test](../../../tests/ui/test_native_dialogue_recovery.py) [AOT UI](../../../tests/test_native_ui_text.py) · [Choice fixture](../../../tests/test_native_external_dialogue.py)

## Balloon speaker names

Style 0 binds the name record 0x417810, native image descriptor, dialogue slot and caller 0x116588. IDs 1–10 and 49 use .at1ui. The native caption catalog exposes 151 additional accepted strings. Try a single 24px size within 116×24, with a 38-source-pixel bearing from the speaker's side. Fixed panels retain their center. Unfitted names use the source image producer. Preserve the side, paint, outline and fade.

In Windows compare the same speaker through field/Items card and balloon, both sides at 4:3 and 16:9. Use 1:1 crops at matching shown sources, and join [at1-name] with the displayed frame.

## Layout and control grammar

### Common dialogue text body

- The five-slot loop 0x13e9c0 → 0x13e8c0 → 0x13233c admits bank-0, left-aligned, unit-scale bodies. Bind the live slot copy or its exact derived layout. For translated private glyphs, use the selected text_font_profile shared with the 24px adapter. Mixed or unsupported outlines use their typed font producer. Cache verified token admission by identical source bytes through the terminator and font generation.
- Capture positions and tint before 0x131598. A fresh fixed16 glyph journal carries live reveal, fades and source resets. Unmeasured CR stays with the source row-metric writer. Resume reconstructs the journal from RAM. Use the complete 640×448 canvas and bound the typed payload to it.
- Publish ink after preceding chrome and retain the target captured by the source. Relocation checks every handle, source dependency and storage extent before changing the group. Dialogue and party HUD reserve the phase-dependent padded destination span (including 30→31 px) before publication. Actor anchors can place the tail independently. Activate the click target after a successful Present of the matching source, slot and draw serial.
- Interpolated frames blend the retained clipped ink tile into the world at the authored point in draw order. Later draws can cover the ink, and scene depth remains intact. If ink retention fails, the source draw completes and that sample cannot use the optional motion recipe.
- Verify source layout/recovery, both dialogue sides, target handling and interpolation using [AOT UI](../../../tests/test_native_ui_text.py), [dialogue recovery](../../../tests/ui/test_native_dialogue_recovery.py), [qhd-portrait-dialogue](../../../tests/rendering/presentation/run_native_motion_prefix_vulkan.py) and [CT24/CT32 motion](../../../tests/run_qmap_apron_vulkan.py). The latter uses --dialogue-motion-only. For PLAYER capture matched --scene-audit and --present-frame results and compare same-source lossless drawables. Measure frame time in a separate run.

#### Визуальная регрессия: кристалл и люк после первого боя

На [холодном русском маршруте](../../testing/qa-ru-nemo-route.md) сравните JP и RU в Event/1.evd. Для 145 проверяйте четыре строки и тонкие штрихи на соседних исходных кадрах 144/146. На 159 снимите 0, 1 и все глифы без подтверждения, затем подтвердите переход к 160. Повторите с режимом «Сразу». Для скачка имени сравните видимый край относительно той же рамки на 144→145, 158→159 и 147→149. Укажите сторону, бокс, source token и владельца canvas. Проверяйте видимую непрерывность на последовательности кадров.

### Shared controls

| Boundary | Invariant |
|---|---|
| Static multiline UI | Measure and draw share one immutable fit with original width, pitch and source row budget. Try authored scale first. Fully revealed plain bodies may use the largest square 95/90/85/80/75% cell (at least 12 px). If the whole run fails, use the original string. Partial reveal keeps its style |
| Generic measurement | [at1_text_layout::reduce](../../../native/at1_text_layout.hpp) replaces only 0x132d70..0x132e24 with ≤20 rows, valid RAM and original budget. Preserve tail, registers and observer. [Fixture](../../../tests/ui/test_native_text_layout.py) |
| Story and copied UI | [text_flow::plan](../../../native/at1_text_flow.hpp) preserves bytes and inserts whole CR tokens. Limits are 20 lines, 255 ordinary operations, 254 columns/line and 4096 bytes including terminator. Keep punctuation, compound CS30, grouped numbers and short linking words attached. Preserve reveal even for final ink-free blanks. Reparse and check height before publication. [Fixture](../../../tests/ui/test_native_text_flow.py) |
| Images and spacing | IMxx descriptors at 0x58dfc8 give fixed16 dimensions. 0x133488/0x13336c add floor(localWidth/D) to context+52 without changing +48. At D352 the count is 0 for IM00/03/04/08/09 and 5 for IM07. SP20 advances 32 fixed units without changing counters. [Input prompt owner](../../../native/at1_input_prompts.cpp) |
| UTF-8 | Reject surrogates, overlong/truncated sequences and values above U+10FFFF. Diagnostic decode consumes one invalid byte. The caption owner also checks font, supported controls and length. [Fixture](../../../tests/ui/test_native_utf8.py) |

## Editing field labels, party-card names and stock System values

Save native-labels.at1text in UTF-8 next to the active user-data/player-settings.ini and restart. Include only the values to change. Blank and # comment lines are allowed.

```text
AT1-NATIVE-LABELS-1
field.4=Новое меню
actor.0=Имя
speaker.1=Герой
system.instant=Сразу
system.character-by-character=По буквам
system.off=Выкл.
system.on=Вкл.
```

| Keys | Scope |
|---|---|
| field.4…field.17 | Retail field-menu selection IDs, in menu-table order |
| actor.0…actor.7 | Slots in the actor table, for admitted field/Items cards |
| speaker.1…speaker.10, speaker.49 | Translated style-0 caption IDs while the Russian UI package is active |
| system.instant, system.character-by-character, system.off, system.on | Four stock System values. Off/On apply to each admitted use |

Each literal value fits one line, up to 21 characters and the live widget's actual ink bounds. If an edit fails to fit, the unedited native label is used. Invalid headers, keys or values reject the whole file and log the cause. Use a regular file. [Host label fixture](../../../tests/ui/test_native_label_edits.py)

## Field Items names

0x2c4974 → 0x31adf4 → 0x142730 → 0x142338 identifies the mode-3 type-15 item row. 0x31b044 publishes command 3 with the live resolver pointer. Require the exact callers, visible row, command, object and bounded plain glyphs from the pinned retail FontList. Quantity +16 is decimal, +20 is tint. Empty tabs, mode 4, controls and dirty fonts retain their source producer.

Stock names reserve 12px per quantity digit. Russian names reserve a fixed 40px (three digits and a 4px gap), so changing the count never reflows the name. The 24px row fits one 16px line or two lines of at most 12px each. Breaks respect the translation's nonbreaking spaces.

For the purple Upgrade crystal beyond the first Viola save, join native Items name drawn: source=009b71b8 row=0 commands=5 with the actual frame. Compare the level icon and quantity separately. In the stock Items card, translated 0092e138 (equipment category) and 0084e440 (quality) use separate apertures. The quality caption starts at X=10 and the first star at X=48.

### Field Items descriptions

0x2c5d60 → 0x2d8b70 resolves description at 0x421ec0+24. The exact mode-0 panel uses a stock 18px square font and 4px gap. Its four-row aperture is 234×88 at card-relative (24,151). The next field starts at y=243. Require the live template, callers and style. Use the Japanese source when the full fit fails.

### Character status and profile

Status draws a live copy of the widget list at panel+212, not the static
template. Prove the panel, animated origin, slot and callers through
`2c18ec → 2c09b0` before using its apertures. The stats card can then use
the existing localized Critical caption. On the detail pages the actor name
owns the heading; in the roster picker the heading uses the localized
Parameters caption. Do not mask the whole panel or other shared titles.

On page two, the stock 100-column text object does not describe the visible
width. Age has 56 px before the number. The three preference labels and
values use separate 77 and 174 px apertures at x=12 and x=94. Keep the
numeric widgets and unit artwork fixed. The 292×347 document starts text at
(27,21), with 234 px for 14 rows. Preserve the selected biography's authored
CRs and fit all text; the game, not the catalogue, selects the story stage.
Restore the original text object, including its X anchor, after each draw.
[Layout tests](../../../tests/ui/test_native_help_layout.py) exercise the
retail table pointers for eight characters and all 43 biography variants.

### Illustrated Help pages

Paper text starts at (24,39), artwork at y=178. Fit plain/CR-only pages into 252×136 with a 3px artwork gap. Select the largest admitted square style and use the explicit row budget. The 0x1171bc seam precedes final origin stores. At 0x13233c prove the final origin and owner, apply the immutable pointer, cell, gap and CR plan together, and restore stock fields on unwind. Inline images and alternate controls use their own bounded route.

### Skill descriptions: one family profile, complete Russian first

0x1cf51c → 0x32a010 → 0x183e3c provides the description at 0x436110. Its nine 18px cells, 6px gap and four rows start at y=83. Authenticate the descriptor, pointer, draw chain and full reveal. Impulse body file offset is 008a3600, title 008a35f0. Cost, type and number are separate widgets.

Choose the largest common 100/95/90/85/80/75% square style covering at least 95% of the feasible full descriptions in the 35-row family. Exceptional entries can try a smaller style while preserving pitch and glyph aspect. Only this authenticated full-reveal card may use a visibly marked word-boundary excerpt after full fitting fails. Preserve grouped numbers (250 000 stays whole) and keep the full authored text immutable. Check real Windows glyph metrics and complete names after selecting the family scale.

### Generic centered single-line widget titles

0x1325d0 centers by count×D/2, while 0x1321d4 advances by measured ink steps. The unmeasured, full-reveal, unit-scale type-15/16 style-1 title uses the last full cell plus earlier advances for centering. Restore pointer and anchor on unwind. Check White Armor with a Windows replay. Attack plates have their own producer proof.

### Skill-cost label source binding

[inspect_ui_consumer.py](../../../tools/inspect_ui_consumer.py) with --offset 0084e7a8 finds the default at 0x4361b8. 0x32a16c instead writes 009622e0 (消費ＨＰ), 009622c0 (activation) or 009622d0 (recovery). The number comes from 0x32a174 → 0x184108. Use the three actual source offsets. For HP, «Цена HP» fits the original numeric anchor. The scanner can admit a paired low half in a transfer delay slot. Indexed loads may need source inspection beyond its scan window.

### Semantic grouping instead of typographic guesswork

Use U+00A0 for semantic joins in plain static .at1ui text. AT1UI01 F0A2 binds against the retail FontList and normalizes to F040 plus a source-offset join before guest publication. The planner tries all feasible row counts across authored paragraphs. It first honors all joins. If a static full-reveal run cannot fit, it may break the minimum number of optional joins while keeping words, grouped numbers and short linking words intact. Full text has priority over excerpts. The portable check covers all 35 installed Skill descriptions using the bundled face's FreeType metrics.
