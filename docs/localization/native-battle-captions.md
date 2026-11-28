# Редактирование подписей боя

Откройте `localization/ru-opening/battle.at1text` в Блокноте или другом редакторе UTF-8. Меняйте текст справа от табуляции, сохраняйте файл и перезапускайте игру в режиме «Русский пролог». ID слева связывает подпись с её местом в игре. После изменения текста шрифт, контур и размещение применяет сама игра.

В комплектной таблице 22 подписи.

Кегль, отступы, baseline, обводка имён и внутренние области заголовков доступны
по именованным ID в `config/ui-layout.json`. Начните с
`python tools/ui_layout.py show battle.commands`; [маршрут редактирования UI](../ui/ui-authoring.md)
объясняет единицы, генерацию заголовков и пересборку. Текст остаётся в `.at1text`.

| Исходный атлас | Подписи | ID |
| --- | --- | --- |
| `AT_RING_MOJI` | 10 команд кольца | `battle.command.*` |
| `AT_BATTLE` | 8 имён персонажей и подписи HP/MP | `battle.name.*`, `stat.hp`, `stat.mp` |
| `AT_BATTLE2` | «Рейватель» и «Команды» | `heading.reyvateil`, `heading.commands` |

Для отдельной копии таблицы можно указать путь при запуске.

```powershell
.\ArTonelico.exe --language ru-opening --battle-text "D:\Мой перевод\battle.at1text"
```

Файл также задаётся параметром `battle_text` в `config/launcher-defaults.ini`. Значение `off` отключает таблицу. Параметры `--native-battle-names 0` и `--native-battle-commands 0` отключают соответствующие группы. Для текста используются нативный рендерер и комплектный `menu.at1labels`.

## Формат

- Сохраните заголовок `AT1BATTLE1` в первой строке.
- В каждой записи между ID и подписью должна остаться одна табуляция. Поддерживаются печатные ASCII-символы и русские буквы, включая `Ё` и `ё`. Подпись состоит из одной строки длиной до 40 символов.
- Строки с `#` в начале и пустые строки пропускаются. В своей копии можно оставить только нужные записи. Имена и команды без правок используют базовый текст. Заголовки панели и подписи характеристик включаются, когда в таблице указана хотя бы одна строка соответствующей группы.
- Сохраняйте UTF-8 с BOM или без него. Некорректная запись вызывает ошибку с номером строки. Если изменённая команда не помещается в свою игровую область, runtime сохраняет её каноническую нативную подпись с общим кеглем кольца и выводит ID в журнале. Если не помещается сама каноническая группа, весь набор команд остаётся исходным. Для остальных подписей неподдерживаемая геометрия сохраняет прежнюю подпись.

Отдельные изображения рамок, иконок, шкал и цифр продолжают рисоваться по исходным игровым правилам. Сопоставление проверяет реальный источник, владельца и геометрию пакета отрисовки.

## Source-bound admission and fallback

The normal catalog/font validation and source guards still apply. Supplementary
routes additionally require the exact original widget, all immutable widget
bytes, all eight/ten source descriptors, recovered owner instructions, and the
real list/wrapper/caller return chain. The name widgets are `4a2da8` and `4a2f58`,
table `49d970`; commands use widget `4a39a8`, table `49de30`. A copied widget, other
caller, changed geometry/table, or unsupported index stays on the original draw.
In particular, the name owner's special index **10** is not replaced.

The original frame remains untouched: it is a horizontal three-slice with fixed
29px height, not a nine-slice. No RAM edits or state surviving an original DMA
yield are introduced. The existing flush/resume handshake and current per-frame
position/tint/opacity are retained. Failed submission returns to the original
sprite rather than dropping the caption.

## Validation scope

`python -m unittest discover -s tests/ui -p test_native_battle_captions.py` runs
asset-free preparation/fallback checks. Optional `AT1_ELF` and
`AT1_LABEL_CATALOG` inputs exercise the **actual production draw function** with
source-bound retail bytes, a simulated CPU/stack and a submit boundary. These
assets are not distributed by the tests. Set `AT1_SANITIZE=1` on a supporting
compiler to enable ASan and UBSan.

The consumer fixture covers all 26 widget/row combinations, independent flags,
flush/resume, rejected submission, changed sources/stack/widget, invalid index,
watch mode, exhausted budget, alpha bounds, and no guest RAM/CPU mutations.
This is not live battle, full AOT execution, GPU, or game-save acceptance.

## Native battle sprite materials

With the installed Russian text table and the authenticated caption font, the
native renderer prepares battle labels as transient RGBA8 materials. The
existing text file and keys also control these rendered sprites. The game
loads the text at startup.

The authenticated loose resources from `fpack/battle.fp` supply the three
original sheets. Each original command, name, heading, or stat sprite is
identified by its exact fixed-point UV bounds and by its original indexed
image and latched palette. The two raster paths use the same generated
material for the admitted sprite, with its original geometry, scissor,
tint, alpha tests, blending, and draw order. Other sprites continue to read
their original image and palette. Missing or unverified source evidence leaves
the original sprite in place.

The mode needs the loose retail battle resources already supplied by the
component-data PLAYER. It uses the bundled Unicode caption face and the
existing `battle.at1text` file. It needs no replacement image files or optional
HD pack. Japanese uses the regular original sprite path.

The asset-backed test in `tests/ui/test_native_battle_captions.py` exercises the
material dimensions and alpha, the original-language path, and the effect of
editing two UTF-8 rows. For a rendering acceptance run, capture the actual
displayed first ring and party HUD. A `prepared` line from the renderer means
it submitted a candidate material. Compare the displayed region to verify
that the renderer preserved the sprite placement and drew the edited word.
Set `PS2_AT1_BATTLE_MATERIAL_TRACE=1` for this diagnostic run.

## Live battle numbers

The native producer reads party HP/MP and Burst values from their live widget
lists at `1163E4`, before the shared `116588` widget dispatcher, decimal formatter,
or GIF writer runs. It owns complete current/slash/maximum groups and complete
percent/value groups. Exact caller frames, sibling list shape, font records,
scale, tint, and the resident texture-manager entry establish the source. The
native graphics consumer separately verifies the immutable `AT_BATTLE` resource,
indexed texture contents, prospective or already latched CLUT, and draw state.

Each accepted group uses the existing ordered native UI transport. Previously
queued chrome first passes through the original `10694C` flush; its return to
`1163E4` reconstructs the group from current RAM. No pending row, guest pointer,
or host continuation must survive a state load. A refusal leaves the group
uncommitted and the original list executes it once. After renderer acknowledgement,
the adapter updates the resident texture LRU, font/scale/color selection, and
ALPHA mirrors, then advances the existing list loop past the group.

On that accepted path the original decimal formatter, glyph writer, and numeric
GIF packets are skipped. The renderer retires their exact typed register
transitions after accepting the native raster, including percent-first source
order and opaque numeric RGBAQ sign extension. The old post-packet row ring and
GS number-shape parser have been removed. Other scene numbers still use their
existing producers and rendering path.

Numbers work in Japanese and the Russian prologue. The editable UTF-8 table
continues to control labels such as HP/MP labels and ring commands.
Optional `format.stats` and `format.burst` rows in the same UTF-8 table control
the numeric text at the next launch. The stats pattern must contain
`{current}` and `{max}` once each. The Burst pattern must contain `{value}`
once. The commented examples show how to change field order or move the
percent sign. The parser treats a literal percent sign as text and accepts
up to 256 UTF-8 bytes and 96 Unicode scalars per pattern.

The numeric glyph set covers digits, ASCII spaces, and the slash for stats or
the percent sign for Burst. An alternate line that needs an unavailable
glyph or exceeds the available width uses the default format. Japanese
keeps its default numeric format when the edited Russian table is absent.
Unsupported values or formats, overlapping fields, changed font/sprite records,
unready texture or palette state, uninitialized libc state, and unverified draw
state use original rendering. A group is handed off before its packets exist,
so fragmentation into GS draw batches is no longer an admission condition.

The original retail battle font contains two sizes. Party stat digits advance
9 pixels and use the small slash; Burst digits advance 19 pixels and use the
larger percent glyph. Stock palette colors, baseline, and field alignment come
from the corresponding font and draw list. The native text run keeps neighboring
atlas artwork out of the number coverage. In widescreen, the Burst percentage
uses the verified live party aperture when the team is visible; its canonical
source geometry and register retirement remain unchanged.

`tests/ui/test_native_battle_numbers_source.py` executes the pinned retail list,
widget, font, LRU, ALPHA, sign, numeric writer, and flush bodies against the native
producer. It compares typed runs with actual original packets, all live RAM
outside the bypassed child scratch frames and the intentionally replaced packet
cursor fields, callee state, both scratchpad banks, prior chrome, renderer refusal,
and depth/yield/state restoration. Libc decimal conversion and hardware DMA are
controlled endpoints. The existing list budget and preemption boundary remains;
the removed formatter loops are not charged an invented cycle estimate. These
CPU and renderer fixtures do not establish gameplay timing, Windows PLAYER
acceptance, or a visual comparison with the Japanese original.

For a private diagnostic run, `PS2_AT1_BATTLE_NUMBERS_TRACE` can name a
comma-separated list of captured render frames. `1` enables a bounded first
set of placement messages. The exact placed values and displayed frames
together verify that the native renderer used the live integers.
