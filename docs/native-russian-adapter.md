# Native Russian presentation — сценарий V3 и отдельный UI

## Результат и границы

Канонический scoped repair длинного balloon и западного dialogue U+2026 описан в
[native-ru-presentation.md](native-ru-presentation.md): новый PRE1401E0, private F0A0,
parent integration и отдельный ещё не выполненный игровой gate.

Native-адаптер подставляет source-bound перевод в исходные текстовые consumers, не перепаковывая ISO/ELF/RPK/EVD и не заменяя VM. Для русского начального блока используются **`AT1RU03`** со сценарием и вариантами выбора и отдельный **`AT1UI01`** с выбранными ELF-строками. Редакторский материал и сюжетная граница описаны в [RU_OPENING.md](../localization/RU_OPENING.md).

**Это описание текущей инженерной интеграции, не объявление готового RU-релиза.** Неизменяемый desktop-v9 — отдельный предыдущий выпуск. После исходного UI-дефекта V10 отдельный V12c подтвердил в игре копируемые сообщения и русские имена Лайнера/Шурелии, включая трёхстрочный диалог в боевой сцене. Проверены ограниченные прогоны до 30 000 кадров, а не весь переводческий диапазон. Подстановка конкретных строк не доказывает все меню; финальные архивы и их SOURCE ещё проходят отдельную приёмку.

| Поверхность | Подготовлено / реализовано | Граница доказанного |
|---|---|---|
| Сценарный authoring | 1405 targets / 2060 text-сегментов Event/0..60 | Сохранён предоставленный перевод, не вся игра |
| Story V3 | 1256 переведённых реплик + 148 подписей выбора; неизменённые титры `Event/1.evd:dialogue/0` проверены и оставлены оригинальными | Все 1404 native targets прошли Windows-проверку без игрового окна; не полное прохождение блока |
| Базовый UI | 264 source-bound записи; 263 direct candidates, один `%s`-шаблон оставлен JP | «Рейватель» проверен в одной сцене; контролируемые AOT-проверки не равны визуальной приёмке всех строк |
| Реальный V12c | 30 000 кадров, 41 story substitution; UI unique_seen=6, draw=18 714; UI/story refusals=0, AOT misses=0 | Кадры Лайнера/Шурелии и карта памяти; не все строки/меню и не победа в бою |

Для игрока маршрут — [инструкция лаунчера](../README-launcher.md#русский-пролог-обычное-включение). В PLAYER с обоими комплектными пакетами и совместимым runtime `--language ru-opening` выбирает `localization/ru-opening/opening.at1ru` и `basic-ui.at1ui`, `present`, пропорциональные метрики и M PLUS Rounded 1c Medium. **Японский остаётся default** (`--language japanese` / `language=japanese`); наличие пакетов само по себе русский не включает. Игроку достаточно своего ISO: bootstrap использует настоящий boot ELF и уже открытый RPK образа, ручное извлечение не требуется. Это не обещание, что текущая рабочая сборка уже прошла финальную приёмку.

Полного русского сценария, полного UI, всех battle/menu consumers, текста на изображениях, pagination и аппаратной приёмки Steam Deck/Proton здесь нет. Внешние ISO, HD-пак и пользовательские сохранения не перезаписываются.

## Сборка пакетов из SOURCE

SOURCE содержит инструменты и открытый код, **но не translation kit или готовые RU-пакеты**. Для authoring подготовьте отдельно:

1. Свой совместимый retail-источник: каталог с `SLPS_256.04` и `RPK.BIN`, приватно извлечёнными из собственного ISO. `RPK.ID` необязателен; при его наличии таблица сверяется с ELF. ELF SHA-256 — `2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15`, RPK SHA-256 — `d8de9ee3f846e7e5db2561a25f355742c118916fe08815731a21be607e3c7784`.
2. Отдельно предоставленный `ArTonelico-I-RU-opening-01.zip`. Распакуйте его приватно; `AT_TRANSLATION_KIT` ниже указывает на вложенную папку **`ArTonelico-I-RU-opening`**, в которой непосредственно лежат `opening-ru.overlay.json`, `basic-ui-ru.source-bound.json` и две заполненные XLSX. Промежуточной `delivery/` в этом архиве нет.
3. Python 3.10+ для компиляторов пакетов; им достаточно stdlib и соседних модулей из `tools/` того же SOURCE. Только повторный импорт XLSX дополнительно требует `openpyxl` (проверено 3.1.5), не Excel.

### Готовый overlay → native-пакеты

Пример для Windows PowerShell из корня распакованного SOURCE. Задайте `AT_RETAIL` и `AT_TRANSLATION_KIT` существующими местными путями, `AT_RU_OUT` — **новой приватной папкой вне SOURCE и входных деревьев**. Никакие пути рабочей станции сопровождающего не требуются.

```powershell
$retail = $env:AT_RETAIL
$kit = $env:AT_TRANSLATION_KIT
$out = $env:AT_RU_OUT
if (-not $retail -or -not $kit -or -not $out) { throw 'Set AT_RETAIL, AT_TRANSLATION_KIT and AT_RU_OUT' }
if (Test-Path $out) { throw 'Choose a fresh private AT_RU_OUT folder' }
New-Item -ItemType Directory $out | Out-Null
$catalog = Join-Path $out 'retail-catalog.json'

# Создать каталог из своего источника, а не искать его в SOURCE/translation kit.
python -B tools/artonelico_resources.py catalog --root $retail --out $catalog
if ($LASTEXITCODE) { throw 'source catalog failed' }

# --version 3 обязателен для этого блока: default компилятора всё ещё V2.
python -B tools/compile_native_text_overlay.py --version 3 `
  --source $retail --catalog $catalog `
  --overlay (Join-Path $kit 'opening-ru.overlay.json') `
  --output (Join-Path $out 'opening.at1ru')
if ($LASTEXITCODE) { throw 'story package failed' }

# UI compiler читает отдельный source-bound JSON из принятой книги UI.
# Флаг сверяет точную базу из 263 записей и добавляет принятую подпись ID 49.
python -B tools/compile_native_ui_text.py `
  --elf (Join-Path $retail 'SLPS_256.04') `
  --catalog (Join-Path $kit 'basic-ui-ru.source-bound.json') `
  --add-viola-caption `
  --output (Join-Path $out 'basic-ui.at1ui') `
  --report (Join-Path $out 'basic-ui.compile-report.json')
if ($LASTEXITCODE) { throw 'UI package failed' }
if ((Get-FileHash -Algorithm SHA256 (Join-Path $out 'basic-ui.at1ui')).Hash.ToLowerInvariant() -ne `
    '6b4491cea1fd6b7083df4ed4700ddbe748e7cd59dd684ee9d34ccf9768812bfb') {
  throw 'Canonical UI SHA-256 mismatch'
}
```

Выходные файлы должны быть новыми: компиляторы отказываются от overwrite. `opening-ru.compiled.json` из translation kit — валидированное Unicode-представление, **не** вход `--overlay` и не runtime `.at1ru`. Каталог, заново построенный из своего источника, подходит для компиляции готового overlay; сам compiler заново сверяет выбранные записи с реальными EVD/ELF/RPK. Отсутствующие/несовместимые исходники нельзя заменить каталогом из другого ISO.

### После редактирования сценарной XLSX

Продолжайте заполненную книгу по [WORKBOOK.md](../localization/WORKBOOK.md), не экспортируйте новую пустую поверх перевода. Для штатного импорта нужен **точный исходный файл** `retail-catalog.json`, SHA-256 `5638d3e85e96e155e94bb962d2510c02e588a1c77b2298c0b68421117146f12c`. В translation kit его нет. Возьмите отдельно сохранённый оригинал либо подтвердите точное совпадение восстановленного файла; равенства распарсенного JSON недостаточно для привязки XLSX. Не пересохраняйте каталог ради форматирования.

В том же shell задайте `AT_EXACT_CATALOG`; следующий пример создаёт новый overlay, не меняя книгу:

```powershell
$exactCatalog = $env:AT_EXACT_CATALOG
if (-not $exactCatalog) { throw 'Set AT_EXACT_CATALOG' }
if ((Get-FileHash -Algorithm SHA256 $exactCatalog).Hash.ToLowerInvariant() -ne `
    '5638d3e85e96e155e94bb962d2510c02e588a1c77b2298c0b68421117146f12c') {
  throw 'Exact workbook catalog required'
}
python -B tools/translation_workbook.py import --catalog $exactCatalog `
  --workbook (Join-Path $kit 'ArTonelico-I-opening-ru.xlsx') `
  --out (Join-Path $out 'opening-edited.overlay.json')
if ($LASTEXITCODE) { throw 'workbook import failed' }
```

Затем повторите story-компиляцию с `--overlay .../opening-edited.overlay.json` и **новым** выходным `.at1ru`. UI-книга — отдельная поверхность: сценарный импортёр не импортирует её и не обновляет `basic-ui-ru.source-bound.json` автоматически. Изменения UI должны отдельно сохранять ELF identity, offset, исходные NUL-inclusive bytes и управляющие фрагменты в JSON.

Сборка runtime/GS и зависимости разработчика описаны в [portable-package.md: сборка из SOURCE](portable-package.md#сборка-из-source). Patched `upstream/runtime` и полный standalone GS subtree уже включены: повторно накладывать проектные patches или брать исходники из соседнего checkout не нужно. Рецепт и успешная компиляция пакетов не заменяют новый полный rebuild/игровую приёмку финального RU-кандидата.

## Source identity и владение

Story-пакет несёт точные исходные EVD и хеши ELF/RPK/index, Event/record identity, смещение и длину исходной строки; UI-пакет — ELF hash, file offset, исходные и целевые C-строки. Поэтому `.at1ru/.at1ui` — **не только авторский русский текст**. При запуске сверяются ELF и исходные байты EVD каждого переводимого события, но не весь RPK. Полная сверка RPK остаётся на импорте и в офлайн-валидаторе. При несовпадении запуск в русском режиме должен сообщать причину, а не считаться успешным.

Dialogue-путь: исходный EVD → наблюдённая descriptor/record generation → один проверенный guest heap block → подмена presentation `$s0` после original copy **перед `0x13f2e8`** → исходные store, measure, preload, typewriter, draw и completion. Пять message slots имеют свои reusable derived slices; повторное использование одного не освобождает остальные. Размер японской строки в байтах не ограничивает перевод.

V3 choices имеют точные identity Event/group/option. После проверки parser generation заменяются только соответствующие descriptor pointers на immutable подписи; native количество, порядок вариантов, NULL terminators, VM и результаты выбора остаются исходными. Связь с UI-метриками отзывается до reuse/reload исходного ресурса. Это реализация выбора текста, не заявление о проверке всех игровых исходов.

ELF UI проходит через отдельный observer. Публикация требует точного source address/bytes, поддержанного consumer и валидного scope; одинаковые байты по неизвестному адресу не разрешают подстановку. Подробные seams, deferred `%s` и фактические границы копируемых строк — в [native-ui-text-consumer.md](native-ui-text-consumer.md). Карточные сообщения, имена и прочие copied/formatted consumers требуют собственного доказанного происхождения, а не поиска похожего текста.

### Checked legal heap call — не host arena

Один immutable pool объединяет story/choice/UI и пять dialogue slices. Модули резервируют свои ranges **до первой allocation** через `at1_text_heap.hpp`; отдельного guessed RAM arena, второго allocator или malloc на кадр нет. Pool живёт до завершения процесса.

Проверенный вызов использует настоящий guest allocator `0x100388` на EE owner thread и полный `Cpu` save/restore, кроме реально потраченного runtime budget/time. Поддержанные исходные safe points — `0x13f2e8`, `0x18bdd0`, `0x132af0`, `0x13233c`, с точными word/GP guards. Admission проверяет heap, stacks, защищённые source/descriptor spans, исключения, reentrancy и scheduler state. Узко разрешён только source-bound read-only `EndOfHeap` путь allocator; неизвестные или изменяющие syscalls не становятся допустимыми.

До allocator отказ не публикует translation pointer. NULL после корректного завершения вызова — отказ без публикации. Частичный вызов, timeout, нарушение heap/CPU/scope или drift уже опубликованных bytes — **fatal: завершить сессию и запустить новый процесс**, а не продолжить с мнимым rollback. Cooperative bounds: 2 000 000 runtime budget units / 512 dispatch returns / 250 ms steady clock; это не watchdog для произвольного host HLE.

## Lowering и ограничения native counters

Канонический материал остаётся typed Unicode overlay; compiler не переписывает его и не требует редактировать CP932. `--version 3` выдаёт `AT1RU03`, V2 остаётся dialogue-only compatibility. `AT1RU01` runtime отвергает (`V1 raw-mutation packages retired`); архивный `--version 1` не возвращает raw writer и сохраняет same-or-shorter guard.

- Russian66 используют strict roundtrip CP932 pairs. Printable ASCII95 используют private wire-пары **`F040…F09F`, кроме `F07F`**; GDI получает настоящий ASCII scalar. Dialogue U+2026 дополнительно использует private F0A0 с GDI period-baseline placement; original8163 и choice/UI domain сохранены. Literal authored PUA не разрешены. Все 2279 исходных FontList pairs остаются оригинальными, virtual pairs проверяются на отсутствие коллизий. Полного Unicode/shaping нет.
- U+2028 понижается в native `CR`; исходные opaque runs сохраняются byte-for-byte и в прежнем порядке. Обычный typed текст не превращается в новые команды.
- V3 дополнительно сохраняет **точные** `IM00` / `IM03` (native icons), `VB15` (эффект), `CS30` и `1X`. **`CS30` не `SC30`**: retail обрабатывает его как две обычные native missing-glyph позиции. **`1X` восстанавливает scale 100%, не CR**. Семантика и допустимый grammar — в [`at1_story_controls.cpp`](../native/at1_story_controls.cpp); произвольные `IMxx`, scale/position/alternate-font controls этим не объявлены поддержанными.
- Проверенный copied-UI planner отдельно принимает исходные `IM00/03/04/07/08/09` и `SPxx`: сверяет реальные icon descriptors/размеры, сохраняет порядок source controls и учитывает SP как fixed-unit advance без glyph/column/scale изменений. В коде это внутренний grammar selector `4`, **не новый пакет `AT1RU04`** и не расширение сценарного V3. Исполняемые проверки настоящих ELF-строк и Windows/GDI прошли; приёмка исправленного пути в игровом окне остаётся отдельным gate.
- Package bound — 64 MiB для story, 32 MiB для UI; native target — до 4096 NUL-inclusive bytes, story EVD — до 1 MiB. Для dialogue сохраняются пределы 255 ordinary glyphs, не более 254 между CR, line indices 0…19; planner учитывает actual D/H/N/V, kinsoku, pen и ink-right. Неподдержанное geometry/control или неразрывное слово за шириной дают отказ, не crop, `?` или незаметную обрезку.

## GDI, proportional layout и пять derived slices

`at1_font_raster.*` регистрирует bundled TTF приватно через `AddFontMemResourceEx`, без установки в систему и подмены Arial. Проверяются exact face, фактические font bytes, intrinsic weight, glyph indices и отсутствие crop. Primary — `Rounded Mplus 1c Medium`, weight500/em20/baseline19; alternate — `PT Serif Caption`, weight400/em22/baseline20. Actual Windows-проверка ускоренного font backend сохранила те же 161 tiles/metrics; время font stage не равно времени загрузки игры.

В proportional режиме Russian/virtual ASCII используют GDI advance/bearing и общий pen inset1 texel; прозрачный ASCII space имеет собственный advance. Japanese, исходные fullwidth glyphs и icons не сужаются глобально. Native advance вычисляется из actual D, а не из размера atlas24. Word-wrap готовит CR в отдельном slice **до** measure/draw и не заменяет исходную механику typewriter. Generic UI сохраняет native count-wrap/kinsoku, не обещает dialogue word-wrap.

`proportional=false` сохраняет expanded fixed-grid compatibility, а не снимает bounds. Новый loader принимает старые V2 fullwidth packages; `--legacy-fullwidth-ascii` воспроизводит их lowering. Новый V3 нужен для choices/точных opening controls, а не просто для private ASCII. Произвольная смена масштаба, alignment или gap не считается поддержанной русской раскладкой.

## Parent integration — точный API

Для file-source caller доступны публичные overloads:

```cpp
#include "at1_text_overlay.hpp"
#include "at1_ui_text.hpp"
using namespace ps2::at1_text;
NativeFontConfig font{
    distribution / "assets/fonts/mplusrounded1c/MPLUSRounded1c-Medium.ttf",
    "Rounded Mplus 1c Medium", 500, 20, 19
};
font.registration = FontRegistration::memory_private;
font.proportional = true;
std::string error;
if (!configure(story_package, actual_elf, actual_rpk, Mode::present, font, error)) {
    // Refuse startup with the exact error.
}
if (!ps2::at1_ui_text::configure(ui_package, actual_elf, Mode::present, font, error)) {
    // Refuse startup; configure UI before boot/first allocation.
}
if (state_requires_cold_boot()) {
    // Reject emulator state-load/quicksave/quickload/warm reset before EE/RAM writes.
}
```

Это фрагмент встраивания, не отдельная программа. ISO-only bootstrap использует byte-span ELF / streamed `SourceReader` overload из `at1_text_source.hpp`, а не требует файловый source-каталог у игрока. `configure` process-once до cold boot; `observe_only` не подменяет guest текст. Непустой `present` требует bundled TTF. Обычные внутриигровые memory-card saves этим не запрещаются.

### Direct-label instrumentation

C++20; runtime собирает `at1_text_bootstrap.cpp`, `at1_text_overlay.cpp`, `at1_ui_text.cpp`, `at1_font_raster.cpp`, `at1_story_controls.cpp` с соответствующими headers и guest-heap helper. Windows links — **`gdi32` и `bcrypt`**. `tools/build_windows.py` проверяет canonical/runtime mirrors; активная partial-cache сборка не разрешает менять произвольные headers или старые bindings ради cache hit.

Текущий `instrument_text_units.py` содержит **девять** story hooks: parser `0x195d74` / `0x196014`, record `0x13f444`, setup `0x13f2e8`, glyph leaf `0x131440`, draw/measure advances `0x1321d4` / `0x132cd8`, choice setup `0x18bdd0`, final common balloon safe-area `0x1401e0`. UI hooks принадлежат `instrument_ui_text_units.py`; состав и pinned words следует брать из инструмента, не из старого V2 roster. Только glyph leaf может завершить original body; остальные hooks исполняют исходную инструкцию.

Полная текущая цепочка: **text → fastboot → widescreen → dialogue-pointer → desktop-pointer → recipe-pointer → UI text**. `--ui-text-hooks` требует `--text-hooks`, UI выполняется последним. `snapshot` / `apply` работают на новых output trees; generated game C++ остаётся приватным. SOURCE уже patched: повторное применение исторического patch stack не является этапом сборки.

## Граница PLAYER / SOURCE

| Артефакт | Допустимое содержимое RU |
|---|---|
| PLAYER | Только явно переданная пара `opening.at1ru` + `basic-ui.at1ui` на фиксированных bundled paths; runtime, шрифты и licenses |
| SOURCE | Открытые адаптеры и compile tools, patched runtime/GS, fonts/docs/config/tests; без native-пакетов и исходных игровых каталогов |
| Отдельный translation kit | Заполненные XLSX, Unicode overlays, source-bound UI JSON и редакторский контекст; не маскируется под SOURCE |

При экспорте PLAYER нужны **оба** `--ru-opening-package FILE --ru-ui-package FILE`; SOURCE отвергает эти аргументы. Exporter проверяет обычные файлы, magic/size, SHA/ZIP inventory и изменения входов; он не компилирует перевод и не доказывает runtime-достижимость строк. `.at1ru/.at1ui`, original ELF/RPK/EVD/ISO, workbook/catalog payloads и generated game units не входят в SOURCE. В project `localization/` отбирается только Markdown; upstream runtime и GS экспортируются по reviewed source roster. Все новые RU-модули должны совпадать между canonical и runtime и входить в binding.

Подробные export/verify flags, зависимости и прямой SOURCE rebuild — в [portable-package.md](portable-package.md). Проверка имён/исключений и импортов compile tools не заменяет финальный экспорт: release owner должен проверить фактический ZIP и relocated SOURCE, не одобрять manifest по памяти.

## Проверки и retained evidence

Исторические V2 short/long actual Windows captures (`retail-2f0a3fe2-text-ascii`, две проверки по 14 400 кадров) подтвердили private ASCII, пунктуацию и пятистрочную укладку тестовых реплик, **не перевод всего вступления**. Приватное evidence: `logs/agent-runs/at-ascii-scenes-766b7329bb7548619a2506b9b60d2ff3/`. Эти результаты не превращаются задним числом в приёмку V3/UI.

Текущий no-window opening gate проверил 1256 раскладок (до 261 bytes / 6 lines в проверенной geometry), 148 подписей / 74 choice groups и generation/revocation. Actual V10 story результат и непрошедший UI gate приведены выше. Канонический checkpoint и ссылки сопровождающего на компактные receipts — [MODLOG: RU continuation](../MODLOG.md#ru-opening-continuation--active-after-immutable-v9); runtime source binding и игровые результаты относятся к конкретной сборке, не к любому последующему изменению модуля.

## Оставшийся точный parent gate

До нового RU-выпуска владелец интеграции должен:

- Подтвердить финальный кандидат с уже подключёнными source-proven copied-UI/name paths; загрузка всех 264 записей сама по себе недостаточна. Сохранить границы реальных кадров и проверок controls/icons, wrap, cache miss/upload; не выдавать их за все строки и игровые исходы.
- Зафиксировать согласованные canonical/runtime sources, новый binding/patch и producer receipts **после** ремонта. Не переписывать v9/v10 evidence или старые ZIP, чтобы выдать successor за прежнюю сборку.
- Проверить public ISO-only RU и японский default, фактические переходы диалогов клавиатурой/мышью и отсутствие новых отказов/AOT misses; ограниченный сценарий не выдавать за всю игру/все меню.
- Экспортировать новую согласованную пару PLAYER/SOURCE, проверить membership/CRC/SHA, relocated public entrypoint и свежую сборку из извлечённого SOURCE с собственными source inputs и отдельным translation kit. Только после этого обновлять итоговый release status.
