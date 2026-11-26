# Русификация Ar tonelico: владельцы и границы

| Что меняется | Где работать |
|---|---|
| Готовый диалог, подпись боя, правка конкретной ELF-строки | [Материалы русского пролога](../../localization/RU_OPENING.md) и [редактируемые реплики](../../localization/EDITABLE_DIALOGUE.md) |
| Книга сценария, привязка к retail, повторная компиляция пакетов | [Книга переводчика](../../localization/WORKBOOK.md) → [компиляторы AT1RU03/04 и AT1UI01](../localization/native-russian-adapter.md#сборка-пакетов-из-source) |
| Шрифт, имя, выход рамки за экран | `native/at1_font_raster.cpp`, `at1_name_text.cpp`, `at1_text_overlay.cpp`; [привязка и геометрия](../localization/native-russian-adapter.md) |
| Текст в картинке или меню | [Локализация текстур](../../localization/texture-localization.md), [редактор надписей](../localization/editing-texture-labels.md); для боевых строк — [формат AT1BATTLE1](../localization/native-battle-captions.md) |

## Продолжение кампании

Рабочие материалы продолжения лежат в приватной `builds/ArTonelicoNative/private/localization/ru-campaign/`: `context/campaign-graph.json`, посценовые `context/event-*.md` и авторские `candidates/event-*.json`. Граф ссылается на точные ID японского retail. В нём отдельно живут история мира, порядок показа, условные варианты, знания и отношения на конкретном этапе. Сверяй граф с исходной сценой: он не задаёт неизвестные предикаты VM и не даёт герою знаний из будущей реплики.

`assemble_story.py` берёт только явно написанные цели из батчей и переносит их в заполненную сценарную книгу, проверяя точный источник каждого сегмента, полноту назначенных событий и отсутствие переписывания пролога. `delivery/ArTonelico-I-campaign-ru.xlsx` — редактируемая книга с последним объединённым диапазоном. Редакторские правки закрепляй в соответствующем исходном батче перед следующей сборкой. Не заполняй пустые клетки по совпадению японского текста.

Для игры с установленным переводом запускай `PLAYER/Play-RU.cmd`; для проверки рабочей редакции — `delivery/Play-RU.cmd` с её `campaign.at1pack`. Оба запускают тот же `PLAYER/ArTonelico.exe` с установленным `PLAYER/game-data`. Редакционная папка не является автономной поставкой. Вне переведённых ресурсов игра сохраняет оригинал.

## Идентичность перевода

- **EVD scenario workbook:** `tools/translation_workbook.py`. Only B (Russian) and C (notes) on «Перевод» are editable. IDs include a record plus `#text/<segment-index>`; indices include opaque segments. Import requires the exact `retail-catalog.json`, checks fixed cells/sheets and invokes `compile_overlay`. Do not add UI/graph sheets or edit the fixed instruction sheet. Continue the populated workbook rather than exporting blank over accepted translations.
- **ELF UI:** separate from the scenario catalog. Its workbook/catalog binds exact ELF SHA-256, file offset, original NUL-inclusive CP932 C-string bytes/text and Russian target. File offsets are not EE virtual addresses. Preserve duplicate strings at distinct identities and real `%s`/CR/IMxx/SPxx controls. A dialogue substring is not automatically an addressable menu label.

To edit existing packaged ELF labels without the private UI workbook, use the [Nemo edit and pack recipe](../../localization/RU_OPENING.md#правка-двух-elf-подписей-немо-без-книги-и-перерисовки). It emits one replacement `AT1UI01` against the exact base package and retail ELF; it does not replace the bitmap map labels.

Use the documented compiler/render route: Unicode `compiled.json` is not runtime `.at1ru`, and menu/name/choice/dialogue consumers differ. Preserve EVD protected ASCII runs—commands, Hymmnos and ordinary ASCII—from the typed source catalog, not reconstructed translator text. Japanese byte length is not a target length limit. For a new or failing native consumer, use the specialist branch below rather than retracing all native paths for each workbook edit.

## Source and narrative identity

Japanese retail and the English prototype can both identify as `SLPS_256.04`; bind the full ELF/RPK/index, not serial or raw ordinals. Japanese retail supplies meaning; English and fan wikis provide context.

The inspected Japanese corpus contains incompatible prologues in Event/1 versus Event/3 and incompatible Jack introductions/motivations in Event/14–29 versus Event/30–42. Event/29 and Event/42 are campsite variants. Event/50's tail contains conditional battle tutorials after the aftermath in file order. Preserve/translate all identities; numbering alone proves neither execution chronology nor unused status. Generic speaker hint55 is not a global character identity.

When story graphs are requested, distinguish calendar events from later dreams/memories, variants from repeated events, character hypotheses from facts and wiki knowledge from stage-local character knowledge. Attach source IDs/hashes/quotes and time-bound relationships. The Nemo endpoint is the A.B.R. attack, battle/tutorials and immediate aftermath, not a boss inferred from an earlier numeric resource ID.

Maintain the project glossary/voices. Preserve source recipe/material/code disagreements unless the real recipe/VM consumer resolves them; consistency is not permission to repair the script silently. Durable wiki-derived graphs need full revisions with URL, revision and body hash, not truncated extraction.

## Тире в русских репликах

Сверяй функцию знака по японской реплике целиком. Оставляй авторский обрыв, перебивку или паузу на том же месте; японский `ー` сам по себе не повод ставить тире. Добавленное ради русского синтаксиса тире убирай естественной связкой, запятой или границей предложений без новых фактов и без потери интонации. Дефисы в словах, числовые минусы и технические разделители сохраняй. Если в оригинале только многоточие, не превращай его в тире.

В кампании `ru-campaign/story_editorial.py` показывает полные JP/RU реплики со знаками для чтения, но ничего не заменяет. `assemble_story.py` накладывает ручные дельты `editorial/long-dash-*.json` после исходной проверки книги, только если совпали японская часть и прежний русский текст. Проверяй результат с игровым шрифтом: одиночное тире не должно занимать строку из-за переноса.

## Геометрия, цвета и текстуры

Если UI-пак загружен, а подписи не заменяются, проследи копию строки от ELF до слота и реального вызова measure/draw. Совпадение текста не разрешает подмену: одинаковая строка может относиться к разным объектам. `CS30` и `SC30` не взаимозаменяемы, `1X` сбрасывает масштаб, а ширина IM-иконки не тождественна обычному глифу. Классификатор и обработчик исходной игры остаются владельцами команд.

Для текстуры ключ определяет реальная загрузка GS: формат хранения, индексы, CLUT и состояние материала, не имя файла. Для T4/CSM1 контрольная RGBA32-палитра — 8×2, не 16×1. Не переименовывай DDS для подстановки T4HL/T4HH или T8H: пропусти те же индексы и палитру через штатный writer/hash. CT24 пишет младшие 24 бита; совпадение страницы с верхней плоскостью T8H само по себе не означает изменение пикселей. В DDS сохраняй исходную непрозрачность 128; удвоение для просмотра не меняет файл. Каталог доставки содержит только manifest и указанные `textures/<key>.dds`.

[Заметки китайской команды по форматам](https://wiki.singinghill.top/逆向:工具) полезны при ручной проверке TIM2: редактор OPTPiX может показать только первую из нескольких палитр. Сверяй число записей CLUT и альфу исходника до и после экспорта. Параметры распаковки `AT1_en` оттуда не относятся автоматически к японскому retail.
