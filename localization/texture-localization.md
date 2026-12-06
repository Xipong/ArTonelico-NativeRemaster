# Запечённые японские надписи — русский source-bound slice

## Parent acceptance: V16m, видимая «Справка»

После исправления runtime bitplanes и source-hash lifetime cache родительский
холодный nativeV16m прогон прошёл12 000EEframes,exit0,1920×1080/internal4×,
hd0/locale42. На настоящем финальном2560×1792 readback читается **«Справка»**,
без обрезки и явных артефактов. Header pixels в кадрах11900и12000 побитно равны.
Фактический source-bound T4HH key — `1e6d24d79cd382b7-cea47bcbadaadddd-00001dec`.
Native loaded4DDS/draw8668/bad_dds0; это не утверждение показа всех80областей.

Выбран clean pack **work-live/delivery**:15logical atlases/80regions/42keys,
manifestSHA2e40c41f7394f44a1f72a59aa0c736122afda51516374a8b14ae897ec35efc04.
`work-live/parent-acceptance.json` отделён от прежнего K data-only failure.
Игровой evidence: `at-m-help-native-accept-7e1f30ce549b4a088ba0eea91878ba84/kept/out/help-evidence.zip`.
Wall218.1145с/processCPU174.5469с; uncapped/silent diagnostic, **не normalFPS/audio**.
Прогон использовал только virtualPS2controller, копиюagentQAcard и private
non-input desktop, без user-data/visible-input изменений.

Верхний текст объяснения и список тем остались отдельными font-glyph consumers.
Приёмка относится к указанному bitmap title, не ко всей справке/90минутам.
`coverage_verified=false` сохраняется; нижеследующий K blocker — история,
не текущее состояние nativeM.

## Runtime-key кандидат: `work-live` (без изменения native/EXE)

Clean input: **`.../texture-localization/work-live/delivery`**. Это прежние **15 уникальных authored-атласов / 80 JA→RU областей**, представленные **42 физическими DDS key-вариантами** (24,646,912 байт): 12 T4-источников × T4/T4HL/T4HH и 3 T8-источника × T8/T8H. Все DDS скопированы byte-for-byte из замороженного `work-next`; ни atlas artwork, ни перевод, ни alpha не перерисовывались. В manifest `counts` отдельно указывает логические атласы/переводы и физические файлы; повторённые `text_regions` в строках вариантов не являются новыми переводами. Все старые packs сохранены.

Причина фактического menu-lookup gap: source TIM2 описывает обычный T4/T8, а menu renderer использует high-index formats. Для нормального T4 native key stream содержит raw GS blocks, а T4HL/T4HH — row-index bytes; замена одного суффикса оставляла бы неверный content hash. Новый authoring-only helper `tools/texture_localization_variants_cpu.cpp` валидирует исходный TIM2/TEX0 **до** разрешённой смены PSM внутри того же индексного семейства, подаёт те же packed indices и RGBA32 CLUT в production native upload/shadow/CLUT/hash. Runtime/Native C++ и V16k EXE не изменяются и не пересобираются. Исходный TBW, в том числе допустимый нулевой, сохраняется без самодельного «исправления».

- Все **42** ключа вычислены consumer-ом и загрузили соответствующий locale-only DDS с native BC3 readback, raw alpha0..128. `work-live/native-format-witness.json` содержит source SHA, отдельные keys по PSM, stdout и связь с 15 базовыми атласами. Это не новая игровая тестовая матрица.
- Для `r2269-m8`, `status/MENU_MOJI3.tm2.lzr`, source SHA `3c12e7556a2b448853caa7c7a6de69d40383b8ccb7ddba2d4d649fe293be9dbb`: T4 `b133a1c6cd3a989f-cea47bcbadaadddd-00001dd4`; T4HL `1e6d24d79cd382b7-cea47bcbadaadddd-00001de4`; T4HH **`1e6d24d79cd382b7-cea47bcbadaadddd-00001dec`**. CLUT тот же; content hash для high formats действительно другой.
- Исходное «ヘルプ» → «Справка» находится в rect `[0,46,69,25]`. Наблюдённый actual native draw f11898/#43: box96,19–164,44; UV0.5,46.5–68.5,71.5; T4HH/128², TBW2, RGBA32 CSM0 CSA0, CLAMP0, no mips. Это отдельный title atlas, не help-illustration TIM и не текст объяснения.
- Clean manifest проходит неизменённый `package_port.texture_locale_manifest`; внутри `delivery` только manifest и перечисленные DDS. Шрифт/masters/CPU witness/QA imagery остаются снаружи.
- **Native lookup положителен, visual acceptance НЕ пройден.** Cold12000-frame V16k run действительно загрузил `1e6d24d79cd382b7-cea47bcbadaadddd-00001dec`, но финальный native display snapshot всё ещё показывает **«ヘルプ»**, не «Справка». Короткая дополнительная съёмка открытия help (f10600…10624) также не дала читаемого русского заголовка. См. `work-live/runtime-evidence.json`, `help-header-native-JA-blocker.png` и `header-transition.png`; `help-header-dds-crop.png` показывает «Справка» только в delivered DDS, не в игре. Не выдавать этот pack за визуально принятый PLAYER.
- Установлен отдельный **runtime blocker**: первый matched title draw — f10603/#0, после него replacement count для help больше не растёт. На f10604 framebuffer становится CT24/base1180, а header остаётся T4HH/base1300 — это физически общие страницы с разными bitplanes. `upstream/runtime/runtime/src/render/gpu/at1_hd_gpu.inc:32–45` отвергает page overlap без учёта CT24 low24 против high-index bits; `hd_written` → `Consumer::invalidate` (`upstream/runtime/runtime/src/render/gpu/at1_hd_textures.cpp:197–221`) сбрасывает validity целых слов. Поэтому следующий framebuffer0 уже не получает coherent header lookup. Исправить это DDS-ключами нельзя: нужен отдельный разрешённый native mask-aware hazard/invalidation repair; C++ в этой задаче намеренно не менялся.
- Оба запуска завершились exit0, собственные PID закрыты; ArTonelico processes на handoff:0. Использовались explicit texture-locale diagnostic override без RU ELF/EVD patches, копия agent-owned QA card, исходная virtual PS2 tape и отдельный non-input Win32 desktop. Без restore и без вмешательства в фокус/мышь/клавиатуру. Это не доказательство обычного JP/RU policy или скорости игры.

Ограничение: **`coverage_verified=false`, 90 минут неизвестны**. Варианты ограничены исходной RGBA32 CLUT/CSM0/CSA0, полным level/CLAMP0 и отсутствием mips. CPSM16, другие banks/regions/mips не угадываются; пояснения и help-illustrations этим pack не переведены.

Повторение на свежий output (общий venv/toolchain; CPU helper удалится вместе с owned run):

```bash
"$W/scripts/agent-storage" run --task at1-ru-format-keys -- \
  env -u PYTHONPATH "$W/scripts/agent-python" "$P/tools/build_texture_localization.py" variants \
  --source-dir "$Q" --inventory "$Q/work-next/coverage-inventory.json" \
  --key-witness "$Q/work-next/source-key-witness.json" \
  --base-delivery "$Q/work-next/delivery" --runtime-dir "$B/runtime-desktop-v2" \
  --output "$Q/<fresh-output>"
```

## Замороженная authoring-база: `work-next` (без C++ rebuild)

Прежний отдельный вход parent QA — **`.../texture-localization/work-next/delivery`**:
**15 BC3 DDS / 80 JA→RU областей**. Исходный `delivery` с 8 DDS / 47 областями и все его источники/receipts оставлены неизменными. Это не заявление о покрытии 90 минут.

- В прежних восьми атласах убраны внутрисловные переносы и микрошрифт: `Снаряж.`, `Вибро`, `Строй`, песенные команды `Сменить` / `Исполнить`, заголовок списка песенной магии `Песни`. Для `再結晶化` используется `Перекрист.`, для `再結晶化後` — `После перекрист.`: никакого двойного «повторная перекристаллизация». Полные термины остаются в `ru`/глоссарии, контекст сокращений записан в recipe.
- Использованы **спроектированные condensed outlines** локально установленного Bahnschrift (`wdth=75`, `wght=700`), не горизонтальное сжатие bitmap/UV. Шрифт — только private authoring input, не новый runtime-шрифт и не payload clean pack. Сохранены исходные цветовые семейства, raw GS alpha и canvas.
- Новые источники: `A7_RESULT2/3` (Добыча / Опыт), `AT_BATTLE/AT_BATTLE2` (8 имён, Рейватель / Команды), `RESULT_MOJI1` (8 имён), `STATUS_MOJI` (8 полных имён и 3 заголовка усиления), `AT_MOJI` (Крит. удар / Скорость накопл.). Непереведённый `インフルエンス変化` оставлен явно до уточнения механики/consumer. Имена поздних персонажей находятся на общих исходных атласах; это не доказательство их появления в начальном маршруте.
- Все 15 прошли actual native CPU source-upload → exact-key DDS lookup/readback с **hd=0 / locale=15**, T4 CLUT8×2 или T8 compound CLUT16×16. Полный header-level upload всё ещё **не** настоящий игровой draw-state match.
- `work-next/VISUAL-QA.md`, `proofs/`, `masters/`, `validation.json`, `native-readback.json`, `source-key-witness.json`, `freeze.json` и `coverage-inventory.json` находятся вне clean input. `minimum_font_size` в authoring tool запрещает тихое уменьшение ниже явно выбранного читабельного порога; default для старых recipes не меняется.

### Справка: установлен producer, но не выдаётся выдуманный key

`work-next/help-routing.json` связывает **16 настоящих topic records** (`0x891280`, stride80), page selector из `table+topic*80+page*8+12`, producers `0x2CD17C…2CD224` / `0x2CCC60…2CCDE4`, sprite1037 / поле image-selector +536 с TIM8 sources. Поздняя source-bound проверка исправила начало descriptor record: **`0x40F74C`, stride12 (`id, flags, pathptr`)**; первый ID126/0x7E. Старое `0x40F750` указывает на flags, не ID127. В исходном inventory **107** help assets: `Y_mule` и `Y_prazuma` не объявлены неиспользуемыми лишь по старой таблице. Показаны страницы encounter, грасмелка (selectors6…11), гармонии (19…23), песенного боя (24…27) и защиты (55…61); выбор связан с настоящими tables, не порядком EVD. Unlock flag — только прочитанное значение, не elapsed-time/VM chronology.

Для encounter topic0/page0/selector0 этот seam закрыт фактическим read-only witness: H0x15B8440→sprite1037→descriptor0xAE8860→originalTIM indices/CLUT→quad137, PSMT8H/CPSM16/TBW4/256², UV0.5→256.5. Source/upload/pixels совпали; PC-event попадание не заявляется. **В самом encounter TIM нет японских надписей**; верхний текст — font glyphs, title『ヘルプ』 — другой MENU_MOJI3 atlas. Поэтому illustration не требует RU DDS. Native lookup для реконструированного ключа этого TIM не заявлен и не нужен ради положительного счётчика. Остальные help images требуют содержательной классификации, не blanket107DDS. Четыре старых tutorial annotation PNG остаются provisional, не принятыми игровыми переводами; `decode_tim` сам по себе по-прежнему preview-only.

Parent сравнивает кандидата с прежним `delivery`, подтверждает actual keys/UV на своём прогоне и сам выбирает pack DIR. Runtime/native/launcher/package/build/INI не менялись.

## Что подготовлено

Приватный authoring root сопровождающего:

```text
builds/ArTonelicoNative/private/localization/ru-opening/texture-localization/
  delivery/texture-localization.json
  delivery/textures/<exact-native-key>.dds
  catalog.json, tim-inventory/, ui-inventory/, coverage-inventory.json
  recipes.json, source-key-witness.json, native-readback.json, validation.json
  sources/, masters/, proofs/, freeze.json, HANDOFF.md
```

В `--texture-localization DIR` передайте каталог `delivery` с
`texture-localization.json` и перечисленными в нём DDS. Упаковщик проверяет
размер, SHA-256 и геометрию каждого файла. В PLAYER он записывает единый
банк `localization/ru-opening/textures/locale.at1dds` и сохраняет манифест
в `localization/ru-opening/texture-localization.json`. Пути `textures/*.dds`
в манифесте указывают на входные файлы автора.
[Форматы поставки и пределы загрузки](../docs/content/textures/hd-textures.md)


Подготовлены **8 DDS / 47 переведённых прямоугольников**:

| Источник | Root/member ordinal | Объём |
|---|---:|---|
| `battle/AT_RING_MOJI.tm2` | 2355/15 | 10 команд боя; Петь / Сменить песню / Исполнить песню |
| `status/MENU_MOJI.tm2` | 2269/6 | 8 японских заголовков/имён, включая Орику и Шурелию |
| `status/MENU_MOJI2.tm2` | 2269/7 | 12 заголовков; разделённые Назначение/Награда и Сохранить/Построение |
| `status/MENU_MOJI3.tm2` | 2269/8 | Снаряжение, Песенная магия, Справка; English-соседи сохранены |
| `map/TOWNMAP2.tm2` | 2504/7 | Немо — город-аэропорт, Деревня Карулу, Платина |
| `config/AT_CONFIG_MOJI.tm2` | 2406/0 | 6 подписей, включая BGM |
| `wm_window/WM_PLACE1_1.tm2` | 2682/3 | Карулу, лес Виола, Немо |
| `wm_window/WM_PLACE2_1.tm2` | 2682/5 | Те же три места в другом настоящем source atlas |

Значение прочитано с японских пикселей; accepted ELF/EVD targets и глоссарий не переписывались. В TOWNMAP2 две другие надписи и в WM_PLACE остальные места намеренно остаются японскими. Перенос внутри маленького bitmap rectangle не меняет исходный UV canvas. Все DDS имеют целый 4× размер исходника, legacy BC3/DXT5, один base level и raw GS alpha 0..128. У masters нет изменений вне объявленных текстовых областей; BC3 остаётся потерным: максимальное отклонение alpha не более 9, вне текста RGB не более 7. Нулевая alpha сохраняется нулевой. При preview alpha удваивается **только для просмотра**, не в DDS.

## Что доказано и что не доказано

- Exact ELF SHA-256: `2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15`.
- Metadata inventory: 2805 roots, 671 FP descriptors / 9030 members; 9718 имён root-LZR + FP members. По явным UI/help/location именам выбраны 247 различных extents, 245 декодированы в previews. Это **не** OCR всех текстур и не доказанный список исполняемых assets.
- Прочитано 7,333,162 байта RPK, включая повторное ограниченное чтение TIM-кандидатов; уникальные выбранные compressed extents — 4,137,538 байт. Полного RPK hash/copy, ISO modification или preload HD нет.
- `tests/texture_localization_key_cpu.cpp` подаёт реальные исходные TIM2 bytes в **настоящие native image upload → coherent shadow → CLUT → XXH3 → ReplacementKey** через существующий fake-CAPI CPU harness. Один RGBA32 CLUT загружается как 8×2 для PSMT4/CSM1, а не 16×1. Используются header TW/TH/PSM/TBW, полный level/CLAMP0, без mips; физические TBP/CBP перемещены без изменения content key.
- Все восемь exact keys реально загрузили созданный DDS и прошли native BC3 texel readback с `hd=0 locale=8`, alpha 0..128. Это **CPU source-upload witness**, не TBP/name guessing и не только DDS index intake.
- **Оригинальный игровой TIM2 uploader/caller, текущие draw CLAMP/TEXA/CLUT-slot/mips и per-label UV в игре этим slice не наблюдались.** Header-reconstructed upload не доказывает исполнение именованного ресурса. Parent должен подтвердить named loader `0x102298` → actual TIM2/GIF upload и фактический draw descriptor для этих восьми assets; alternate region/PSM keys нельзя угадывать.
- Read-only supplied US HD atlas с тем же CLUT hash действительно содержит английские команды. Совпадение палитры не было принято за texture/source match; его ключи не используются для RU retail.
- Листы `proofs/*-before-after.png` показывают source 1×, CPU-проекцию RU 1× и integer 3×; `*-ru-4x.png` — полный DDS readback. Они просмотрены, но не являются игровыми/GPU кадрами.

**Покрытие точных первых 90 минут не подтверждено.** EVD ordinal не использовался как chronology. Справка/обучение остаются отдельным remaining set: 107 source-bound screenshots/illustrations доступны для дальнейшего определения исполняемых страниц и перевода встроенных аннотаций. Также остаются result/status/name atlases, перечисленные в `coverage-inventory.json`. Не все такие файлы содержат японские слова или исполняются в начальном маршруте.

Title New Game/Load Game/Extra/System в проверенных bitmap assets уже английские. Шесть logo/company-credit текстур и Hymmnos не объявлены японским UI. Общие numeric/Latin atlases не перерисованы. Для общего японского ELF glyph cache сохраняется существующий seam [native-text-hooks.md](../docs/localization/native-russian-adapter.md), §6: `0x00c2ee20`, 24×24/4bpp, 21 slots/row, stride256; новый caller/UV для assembled label здесь не установлен. `AT_FONT3` (32 CLUT entries) и `CARD_MAGIC` (768 entries) не получили выдуманной single-bank замены.

## Воспроизведение без игры

Общие Pillow/numpy и M PLUS Rounded 1c уже находятся в workspace. Новые SDK/API не нужны.

```bash
# P — этот проект; Q — приватный authoring root выше.
# Существующий Q не извлекать заново поверх принятых материалов: extractor требует fresh output.
"$W/scripts/agent-python" "$P/tools/extract_texture_localization.py" \
  --elf "$B/retail-files/SLPS_256.04" --rpk "$B/retail-files/RPK.BIN" \
  --names-only --pattern 'title|/battle/|/status/|/HELP/'

N="$Q/work-next" # старый Q/delivery — неизменяемая parent-QA база
"$W/scripts/agent-storage" run --task at1-tex-author -- \
  "$W/scripts/agent-python" "$P/tools/build_texture_localization.py" \
  --source-dir "$Q" --recipes "$N/recipes.json" \
  --key-witness "$N/source-key-witness.json" \
  --font "$N/Bahnschrift-Condensed700.ttf" --output "$N"

"$W/scripts/agent-storage" run --task at1-tex-test -- \
  env AT1_TEXTURE_AUTHORING_DELIVERY="$N/delivery" \
  "$W/scripts/agent-python" -m unittest discover -s "$P/tests" -p test_texture_authoring.py -v
```

Приватный `Q/run-key-probe.py` воспроизводит bounded native CPU witness в owned temporary runtime-source snapshot с canonical HD files и пишет `native-readback.json`; production runtime не изменяет и полностью не собирает. SOURCE содержит только инструменты/tests/эту справку, не original imagery или приватные DDS. Packaging, launcher, native sources и combined game acceptance принадлежат другим владельцам.
