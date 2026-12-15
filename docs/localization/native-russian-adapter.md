# Нативный текст: от русской строки до игрового кадра

Язык по умолчанию — японский. Опция `ru-opening` подключает сценарий и UI; `nemo.at1pack` задаёт явный выбор ресурсов. Это частичный перевод, не замена сценарной VM. Для правки содержания см. [карту русификации](../localization-workflow/ar-tonelico.md).

## Кто владеет текстом

- `tools/compile_native_text_overlay.py` собирает сценарий AT1RU04. Пакет содержит таблицу исходных EVD и переводы реплик и вариантов выбора. При загрузке игра сверяет ELF и содержимое каждого затронутого события. Каталог подписей интерфейса AT1UI01 собирает `tools/compile_native_ui_text.py`.
- Диалог: `at1_text_overlay.cpp` отвечает за слот строки и его время жизни. У рамки style 0 коррекция в `fit_dialogue_balloon` выполняется **после** штатного layout и **до** захвата мышью и отрисовки (`001401E0`). Сначала двигай целую рамку с именем и хвостом. Зеркальные хвосты 4/6 не означают поддержку body styles 4/6. Незнакомые трансформации остаются на исходном пути; не исправляй одну реплику глобальным масштабом текста. Для обычной рамки с русским пропорциональным текстом заранее учитываются поля, имя и хвост. Если автоматические переносы делают окно выше доступной области, раскладка пробует более широкое окно без уменьшения шрифта. Если даже при этом авторские строки не входят, перевод этой реплики отклоняется до публикации и в журнале появляется её ID; исходная реплика остаётся доступна. Пропорциональная русская реплика из переводных глифов, без смешанного шрифта, изображений и команд геометрии, может перераспределить автоматические переносы при той же ширине и числе строк, чтобы не разрывать смысловые связки и по возможности начинать новое предложение с новой строки; авторские переносы и команды остаются на месте. Разрывы связки или перенос частицы («бы», «же», «ли») в начало строки ухудшают её оценку, но допустимы, если иначе реплика не помещается. Короткое самостоятельное предложение после точки не считается обрывком предыдущей фразы.
- [`native/ui/text`](../../native/ui/text) обслуживает копируемые ELF-строки и choices. `at1_name_text.cpp` привязывает подписи style 0 и 1 к 162 исходным дескрипторам. Одиннадцать имён берутся из `.at1ui`; каталог подписей добавляет остальные исходные строки. Нативный вывод использует кегль 24 px и при наличии места расширяет обычную рамку. Если доступной ширины всё равно мало, подпись пропорционально уменьшается и остаётся внутри рамки. После подтверждения нативного владельца draw обязан принять текст. [Правка подписей](../ui/typography/native-ui-text-consumer.md#editing-field-labels-party-card-names-and-stock-system-values) через `speaker.<ID>` действует отдельно от бинарного пакета. Измерение, перенос, typewriter и draw тела используют один текст и одно поколение слота.
- `assets/fonts/profiles.json` связывает поставляемые TTF для диалогов и штатных PC-настроек с метриками растеризатора. По умолчанию используется M PLUS Rounded 1c Medium. Для диалогов также доступен PT Serif Caption. С русским каталогом подписей PC-меню использует полный набор глифов Days One. `PS2_AT1_TEXT_FONT` при прямом нативном запуске заменяет файл основного текстового шрифта. Сборщик и экспортёр проверяют каталог, TTF и лицензии. Русское U+2026 кодируется в приватном слоте `F0A0` как один глиф; оригинальный CP932 `8163` принадлежит игре.
- Проверки каталога без игрового окна: `tests/test_port_launcher.py`, `tests/ui/test_native_text_bootstrap.py`, `tests/test_native_pc_font_catalog_gdi.py` и проверки шрифтов в `tests/test_package_port.py`. Меняйте значения только в копии каталога рядом с тестовым EXE: GDI-проверка сравнивает тайл реального меню со старым и изменённым набором метрик. Активные поля каталога — обычный ASCII без экранирования; остальная пояснительная метаинформация может содержать UTF-8.
- Проверки текста: `tests/test_native_text_overlay.py`, `tests/test_native_ui_text.py`, `tests/test_native_name_text.py`, `tests/test_native_mirrored_balloon.py`. Для игры — [загрузка Виолы с архивной карты](../testing/qa-ru-nemo-route.md). Собранный пакет ещё не доказывает отображения нужной строки в игре.

## Подписи на картах

Нативный каталог `AT1LBL3` поставляет исходный TTF Days One для русских подписей 28 мест на карте мира и пяти городов. Текст хранится в `native/at1_map_captions.hpp`. У карты мира два оформления. Для обычных подписей используется белая заливка с фиолетовым контуром, для выделенных — светло-фиолетовая заливка с тёмным контуром. У городских заголовков белый контур и градиент индиго. Цвета взяты из японских `WM_PLACE1_*`, `WM_PLACE2_*` и `TOWNMAP2`.

Карта мира передаёт подписи через `0x2CFA14`, карта города через `0x2D24A8`. Обе идут через `0x11E3D4` и передают прямоугольник в `0x1148EC`. Перед заменой проверяются список виджетов и индекс, дескриптор текстуры и фактические UV прямоугольника. Подпись рисуется в той же позиции с цветом и прозрачностью кадра. `tests/ui/test_native_caption_font.py` проверяет 61 прямоугольник, затухание, обрезку края и отказ при изменённом источнике на реальном ELF и явных кадрах стека. `tests/ui/test_native_caption_source.py` сравнивает координаты и UV каждого виджета карты с результатом вызова исходного AOT-обработчика.

## Подписи результатов боя

Экран победы использует восемь имён из `RESULT_MOJI1` и короткую подпись «Восст. 1» из `RESULT_PARTS1`. Имена остаются белыми, подпись восстановления бирюзовой, как в японских текстурах. Типизированная отрисовка сохраняет вершины, порядок, цвет и прозрачность игровых спрайтов. Она берёт растеризованный нативный текст из отдельного изображения для каждой подписи. Штатный обработчик виджета продолжает управлять увеличением и затуханием подписи восстановления. Фон, полосы и англоязычные надписи оригинала рисуются своей текстурой.

Имена выбираются в `0x322EF0`. Подпись восстановления в статическом виде проходит через `0x324948`. Во время анимации `0x3249AC` вызывает режим 3 обработчика `0x17FD24`, который подаёт исходные границы либо обычному обработчику `0x1148EC`, либо обработчику с масштабированием `0x114DD8`. `tests/ui/test_native_caption_source.py` сравнивает координаты, UV и состояние после обоих исходных AOT-обработчиков.

## Сборка пакетов из SOURCE

Для текущих авторских целей кампании используйте [компилятор кампании](../../localization/ru-campaign/README.md). Рецепты ниже относятся к отдельным overlay/XLSX и комплекту пролога.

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

python -B tools/compile_native_text_overlay.py `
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
  --output (Join-Path $out 'basic-ui-with-viola.at1ui')
if ($LASTEXITCODE) { throw 'UI package failed' }
python -B tools/compile_native_ui_text.py `
  --elf (Join-Path $retail 'SLPS_256.04') `
  --base-package (Join-Path $out 'basic-ui-with-viola.at1ui') `
  --edits config/ru-system-ui-edits.json `
  --output (Join-Path $out 'basic-ui.at1ui') `
  --report (Join-Path $out 'basic-ui.compile-report.json')
if ($LASTEXITCODE) { throw 'Settings guide layout failed' }
if ((Get-FileHash -Algorithm SHA256 (Join-Path $out 'basic-ui.at1ui')).Hash.ToLowerInvariant() -ne `
    '0c63d4fcd3976a06fdccbe827e4576c78cf15e863c00c03312b3d9c03b26ab8c') {
  throw 'Canonical UI SHA-256 mismatch'
}
```

Выходные файлы должны быть новыми: компиляторы отказываются от overwrite. `opening-ru.compiled.json` из translation kit — валидированное Unicode-представление, **не** вход `--overlay` и не runtime `.at1ru`. Каталог, заново построенный из своего источника, подходит для компиляции готового overlay; сам compiler заново сверяет выбранные записи с реальными EVD/ELF/RPK. Отсутствующие/несовместимые исходники нельзя заменить каталогом из другого ISO.

### После редактирования сценарной XLSX

Продолжайте заполненную книгу по [WORKBOOK.md](../../localization/WORKBOOK.md), не экспортируйте новую пустую поверх перевода. Для штатного импорта нужен **точный исходный файл** `retail-catalog.json`, SHA-256 `5638d3e85e96e155e94bb962d2510c02e588a1c77b2298c0b68421117146f12c`. В translation kit его нет. Возьмите отдельно сохранённый оригинал либо подтвердите точное совпадение восстановленного файла; равенства распарсенного JSON недостаточно для привязки XLSX. Не пересохраняйте каталог ради форматирования.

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

Сборка нативного runtime и Vulkan, а также зависимости разработчика описаны в [../build/portable-package.md: сборка из SOURCE](../build/portable-package.md#сборка-из-архива). Исходники встроенного рендерера находятся в `upstream/runtime`; отдельный GS и прежние patch-наборы не нужны. Рецепт и успешная компиляция пакетов не заменяют новый полный rebuild/игровую приёмку финального RU-кандидата.

Для просмотра реальных границ и выборки из всей доступной кампании есть [экспорт примеров реплик](../testing/dialogue-review.md). Он отделяет моделирование от фактического показа и не принимает решения о качестве переноса.
