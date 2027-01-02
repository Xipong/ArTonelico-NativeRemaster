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
| `AT_BATTLE2` | «Рейватейль» и «Команды» | `heading.reyvateil`, `heading.commands` |

Русские имена врагов (`ENEMYNAME1–5`) и восемь имён партии на экране победы используют тот же каталог шрифта. Родной указатель A–D следует за концом имени врага. Подпись восстановления и три заголовка заряда `CON_MOJI4` сохраняют исходное масштабирование, окраску и порядок отрисовки. Проценты и цифры эффекта принадлежат исходному атласу.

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

## Исходные виджеты и атласы

The normal catalog/font validation and source guards still apply. Supplementary
routes additionally require the exact original widget, all immutable widget
bytes, all eight/ten source descriptors, recovered owner instructions, and the
real list/wrapper/caller return chain. The name widgets are `4a2da8` and `4a2f58`,
table `49d970`; commands use widget `4a39a8`, table `49de30`. A copied widget, other
caller, changed geometry/table, or unsupported index stays on the original draw.
In particular, the name owner's special index **10** is not replaced.

The original frame is a horizontal three-slice with a fixed 29px height.
Each accepted caption uses the current position, tint and opacity from the
completed original draw and enters the same ordered screen queue. A submission
failure is reported as a native rendering error.

## Validation scope

`python -m unittest discover -s tests/ui -p test_native_battle_captions.py` runs
asset-free preparation/fallback checks. Optional `AT1_ELF` and
`AT1_LABEL_CATALOG` inputs exercise the **actual production draw function** with
source-bound retail bytes, a simulated CPU/stack and a submit boundary. These
assets are not distributed by the tests. Set `AT1_SANITIZE=1` on a supporting
compiler to enable ASan and UBSan.

The consumer fixture covers all 26 command/name widget combinations, independent
flags, modified source records and call stacks, invalid index, watch mode,
exhausted CPU budget, alpha bounds, and guest RAM and CPU invariance. The heading
test covers the original song-panel widget when the loose resource pack is absent.

## Native battle sprite materials

With the installed Russian text table and the authenticated caption font, the
native renderer prepares battle labels as transient RGBA8 materials. The
existing text file and keys also control these rendered sprites. The game
loads the text at startup.

The authenticated loose resources from `fpack/battle.fp` supply the three
original sheets. The original widget selects a caption from its verified sprite
record and retail caller. When those resources have been delivered, its ordered
Screen draw retains the chosen pixels, atlas rectangle and exact original
package record. Both scene and window HUD consumers verify the actual indexed
image and latched palette against that record. They preserve the original
geometry, scissor, tint, alpha tests, blending and draw order. A contradictory
image or palette retains the ordinary original/HD material.

The component-data PLAYER with `Russian.at1pack` selects the bundled Unicode
caption face and `battle.at1text`. The source widget owns that selection with or
without loose battle resources. With a delivered original package, names keep
nearest sampling and other caption materials keep the original filter. Without
it, the source keeps its established area-filtered Canvas policy. Both use the
same immutable pixels; graphics startup and a later catalog publication cannot
change an already submitted caption. Japanese uses the original sprites.

A selected, successfully parsed battle table also establishes the runtime
defaults on direct/component-data startup, without a Windows launcher. Names and
commands default to enabled with a table; headings and stats require at least
one row in their respective group. An explicit group flag of `0` takes
precedence. No table and no explicit opt-in retains the original Japanese
sprites, even if a labels catalog is loaded.

The asset-backed test in `tests/ui/test_native_battle_captions.py` exercises the
original widgets, material dimensions and alpha, original-language path, UTF-8
edits, and source choices across resource publication. The production HUD
fixture also checks indexed aliases, changed image/CLUT refusal, delayed leases
and caption precedence over actual file overrides. The Vulkan window fixture
compares both caption sampling policies against an independent pixel oracle.
For full rendering acceptance, capture the displayed first command ring and
full/collapsed party HUD. `PS2_AT1_TEXT_GEOMETRY_TRACE=1` reports caption selection
at the original widget boundary for both policies. It also reports the
resolved caption groups and bounded early heading-owner refusals, before a
geometry record would otherwise exist. The song-panel source test in
`tests/ui/test_native_caption_source.py` covers JP/RU and classic/wide source
observers, using the original generated writer and both resource delivery
policies. This source matrix does not replace displayed-frame acceptance.


The turn queue shows `БОСС` and `ХОД` in Russian. At native image publication,
the caption owner authenticates the original `TURNICON2` indices and replaces
only the two letter regions. The original palette, frame, icons and animation
use their existing material and draw. The retail-backed `test_turn_queue_source_pixels`
compares the two regions and every other index in both languages.

The target-status annotations use the seven cells of `AT_RING` (texture 789,
source sprite table `4a1d10`). Both rows select from the same semantic family:
`攻 防 速 炎 氷 風 雷` — атака, защита, скорость, огонь, лёд, ветер, молния.
In the Russian battle-text profile the indexed upload reuses the original
palette ramps for `А З С О Л В М` in the same 16×16 source cells. The published
plane must match the pinned original TIM4 contents and all seven descriptor
geometries and palette banks. Its transparent silhouette and all neighboring
atlas art remain unchanged. No draw coordinates, row animation or per-target
index mapping are replaced. Loading only the native labels catalog, or an
invalid battle text table, does not localize this family. The retail-backed
`test_status_annotation_source_pixels` exercises both lists' exact source
records, the normal texture publication boundary, every index and palette
bank, and refusal of changed source data. This source-level test is independent
of the output aspect; it does not establish final PLAYER screenshots.

В `CON_MOJI3.TIM` четыре пары эффектов показывают «Защита от огня», «Защита от молний», «Защита от льда» и «Защита от ветра». Направление задают исходные стрелки. Русская таблица боя включает замену только букв при публикации индексного изображения. Цветовой переход берётся из стрелки той же строки, а выбор палитры, положение и анимация остаются у игры. `test_resistance_effect_source_pixels` проверяет все восемь подписей, стрелки и соседние области по `AT1_ELF` и установленному `assets/rpk/fpack/battle.fp` либо `AT1_BATTLE_RPK`.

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
Unsupported values or formats, overlapping fields and changed font records remain with their corresponding native font/image producer before group admission. An admitted number group owns one explicit native draw with immutable image/palette resources and source paint.

The original retail battle font contains two sizes. Party stat digits advance
9 pixels and use the small slash; Burst digits advance 19 pixels and use the
larger percent glyph. Stock palette colors, baseline, and field alignment come
from the corresponding font and draw list. The native text run keeps neighboring
atlas artwork out of the number coverage. At wider-than-classic aspect ratios,
the four original gauge sprites and the complete readout share a fixed
upper-right stack, below the action notices. As in 4:3, the number is centered
above the gauge. The aperture reserves room for the entire widest supported
value, so the center does not change with the camera or digit count. Both
windowed and headless rendering keep that stack independently of the cards.
The 4:3 presentation, canonical source geometry and material ordering are
unchanged.

`tests/ui/test_native_battle_numbers_source.py` compares the pinned retail list, widget, numeric formatting and glyph geometry with the direct native producer. The raw retail output supplies the oracle; production publication uses typed runs, immutable image/palette resources and explicit paint. Checks cover CPU state outside replaced output storage, source ordering, palette selection, depth, preemption and state restoration. Decimal conversion is a controlled boundary. The source list budget remains with its owner; removed formatting loops do not acquire an invented cycle estimate. These CPU and renderer fixtures do not establish gameplay timing or Windows PLAYER visual acceptance.

For a private diagnostic run, `PS2_AT1_BATTLE_NUMBERS_TRACE` can name a
comma-separated list of captured render frames. `1` enables a bounded first
set of placement messages. The exact placed values and displayed frames
together verify that the native renderer used the live integers.
