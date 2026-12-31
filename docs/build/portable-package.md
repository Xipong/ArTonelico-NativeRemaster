# Упаковка native SOURCE и PLAYER

`tools/package_port.py` экспортирует один поддержанный профиль: **встроенный `ArTonelico.exe`, SDL2 и Vulkan**. Все обязательные native stages входят в один профиль.

## Входы

SOURCE содержит port/runtime/tooling sources, текущую документацию и лицензии. Он исключает retail ELF, generated game C++, игровые архивы и компилированные переводные пакеты. PLAYER содержит проверенный Windows runtime, его DLL, fonts, встроенный в EXE курсор, настройки и явно выбранные игровые/локализационные данные. Состав текущего Git checkout шире состава SOURCE.

У каждого нового архива свой `package-manifest.json`: inventory размеров и SHA-256, source identity, producer receipts и provenance.

## SOURCE

```sh
python3 tools/package_port.py --source-only \
  --runtime-source /absolute/project/upstream/runtime \
  --destination /absolute/new-release/ArTonelico-SOURCE.zip
```

Чистое Git-дерево runtime определяется по полному scoped inventory. Изменённое дерево требует нового явного `at1-source-tree-v1` snapshot через `--runtime-binding FILE`; создание описано в [SOURCE-BUILD.md](../../SOURCE-BUILD.md). Извлечённый SOURCE проверяется по собственному архивному source manifest.

## Contributor SOURCE без игры

Передавайте агенту этот ZIP и SHA коммита. Не передавайте клон, GitHub `Source code` ZIP/tar.gz или обычный PLAYER: исторические файлы Git включают retail и готовые пакеты.

На GitHub откройте **Actions → Contributor SOURCE (no game) → Run workflow**, выберите нужную ветку и сверьте SHA запуска. После успешной проверки скачайте `contributor-source-<SHA>` из **Artifacts**. Внутри — `ArTonelico-Contributor-SOURCE.zip` и `SHA256SUMS`. Artifact хранится 14 дней; в каталоге скачанных файлов выполните `sha256sum -c SHA256SUMS` перед распаковкой внутреннего ZIP.

Тот же комплект можно получить на локальной машине с доступом к checkout, Python 3.12+ и Git:

```sh
python3 -B /path/to/checkout/tools/cloud_source.py \
  --revision "$reviewed_sha" --destination "$new_zip"
```

`$reviewed_sha` — точный 40-символьный SHA проверенного коммита, `$new_zip` — абсолютный путь нового ZIP вне checkout, на томе с поддержкой hard links. Команда работает из другого каталога и не читает локальные правки, игнорируемые файлы или пользовательские данные. Архив пишет штатный `package_port.py --source-only`, который проверяет состав, CRC и SHA-256; дополнительная проверка отказывает при обнаружении запрещённых файлов или типовых маркеров приватных путей/ключей. Перед передачей проверьте новые исходники на вложенные данные: проверка не заменяет ревью.

Распакуйте ZIP в новую папку и откройте её как корень задачи. Начните с [AGENTS.md](../../AGENTS.md) и [карты владельцев](../PROJECT_MAP.md). Для стартовой проверки из этой папки нужны Python 3.12+, `pytest`, Git и Clang с C++20 (на Ubuntu 24.04 достаточно `clang++`):

```sh
python3 -B tools/package_port.py --verify "$new_zip" > /dev/null
python3 -B tests/run_portable.py --compiler clang++ \
  --suite test_campaign_source_package.py --suite test_cloud_source.py --suite test_component_data_import.py \
  --suite test_asset_workspace_cli.py --suite test_run_portable.py \
  --suite test_source_tree_binding.py --output "$new_results"
```

`$new_results` — новый каталог для отчёта. Workflow выполняет тот же стартовый прогон на Linux перед загрузкой ZIP; журналы и каталог тестов не загружает. `summary.json` показывает исполнившиеся и пропущенные тесты, а не результат Windows PLAYER. Не запускайте весь набор в расчёте на отсутствие retail-входов: например, `tests/runtime/test_native_state_layout.py` читает оригинальный `fonts.at1res`, которого нет в ZIP. Зависимости других модулей приведены в [проверках компонентов](../testing/portable-validation.md).

В ответе на задачу укажите исходный SHA комплекта, затронутого владельца и фактические результаты проверок. Для подготовки патча вне Git можно создать локальный исходный коммит из распакованных файлов, но его SHA не заменяет исходный SHA комплекта. AOT и игровые проверки с retail-входами выполняются отдельно на Windows PLAYER.

| Можно передать и проверять без игры | Остаётся у владельца retail |
| --- | --- |
| Код порта и адаптеров, скрипты импорта, форматы, тесты с синтетическими входами, документация, лицензии, авторский курсор и OFL-шрифты. Исправить исходник и вернуть diff с тестом можно без запуска игры. | Точный японский `boot.elf` из `SLPS-25604` нужен для реального AOT и сборки Windows. Для запуска и проверки сцены нужны соответствующие импортированные компоненты и отдельная изолированная карта для QA. |
| [Исходники перевода кампании](../../localization/ru-campaign/README.md): только пара `story.targets.json` и `ui.targets.json` с авторским текстом и идентификаторами/хешами, без оригинальных строк или управляющих байтов. Экспорт и проверка ZIP проверяют схему обеих таблиц без игры. | Сборка пакетов из целевых таблиц сверяет исходный JP-текст и байты на собственных retail-входах. Выходные `.at1ru` и `.at1ui` не передаются. |
| Сообщение с SHA, путём к владельцу, синтетическим воспроизведением, ожидаемым и фактическим результатом. | Не передавать ISO/ELF, сгенерированный игровой код, импортированные ресурсы, кадры/дампы, внешний HD, compiled-паки, личные сохранения, полные журналы, пути и ключи. |

Contributor SOURCE — среда для правок, не соответствующий PLAYER выпускной SOURCE: несколько текстовых файлов санитизированы. Приёмку игровых исправлений выполняют отдельно на [штатном Windows-билде](../../SOURCE-BUILD.md) с retail-входами.

## PLAYER

```sh
python3 tools/package_port.py --player \
  --runtime-source /absolute/project/upstream/runtime \
  --runtime-build /absolute/completed-windows-build \
  --mingw-root /absolute/llvm-mingw \
  --sdl-root /absolute/SDL2-devel \
  --vulkan-notices /absolute/reviewed-vulkan-notices \
  --game-data /absolute/imported-game-data \
  --destination /absolute/new-release/ArTonelico-PLAYER.zip
```

Все input paths явные; SDK-каталоги служат источниками соответствующих лицензий. Полный `game-data` сначала создаётся [одноразовым импортом](../content/resources/component-data-format.md). Экспорт сверяет компоненты, logical disc identity и ELF со сборкой. Без полного каталога данных runtime-комплект нельзя запустить как самодостаточную игру.

`--runtime-build` должен быть завершённой сборкой полного профиля с embedded entrypoint, единой записью `native_compilation` и совпадающими исходниками. Она выбирает `at1-native-compilation.json`: происхождение исходного EE-перевода, входной и итоговый inventory, зависимости и обязательные 20 этапов. Неполная компиляция или несовпадающие привязки отклоняются.

При необходимости добавьте:

| Параметр | Результат |
|---|---|
| `--textures PATH` | Только запись внешнего пути в INI; сам пак не копируется |
| `--ru-opening-package FILE --ru-ui-package FILE` | Явное включение обоих source-bound RU пакетов |
| `--ru-opening-edits FILE` | Редактируемый UTF-8 текст, привязанный к RU пакету |
| `--native-labels-package FILE` | Каталог `AT1LBL3` со встроенным TTF Days One и отдельная лицензия. [Сборка каталога](../localization/native-texture-labels.md#compile-and-use) |
| `--ru-battle-text FILE` | Боевые подписи; нужны каталог заголовков и оба RU пакета |
| `--texture-localization DIR` | Манифест перевода и единый банк `localization/ru-opening/textures/locale.at1dds` из проверенных DDS |
| `--native-resources DIR` | Подготовленный пакет `fonts.at1res` |

Языковой контент передаётся явными входами. Пользовательские художественные DDS хранятся отдельно, путь к паку можно указать в INI. Полнота и пригодность перевода не подтверждаются одной проверкой ZIP.

## Проверка и безопасность записи

```sh
python3 tools/package_port.py --verify /absolute/new-release/ArTonelico-PLAYER.zip
python3 tools/windows_toolchain.py /absolute/extracted/PLAYER
python3 tools/package_port.py --help
```

`--check` с `--player`/`--source-only` выполняет preflight без создания архива. Destination должен быть новым, находиться вне входных деревьев и иметь существующий родительский каталог. Existing ZIP, symlink, источники и пользовательские сохранения не перезаписываются.

Exporter проверяет обязательные native sources и receipts, inventory и hashes, PE import closure, имена/размеры архивных файлов и соответствие выбранного профиля. Reader повторно проверяет закрытый состав архива; внешние GS payload/provenance и отдельный launcher внутри архива запрещены. [Elemia](../../launcher/UPDATES.md) собирается отдельно и устанавливается рядом с уже распакованным PLAYER. Его исходники находятся в `launcher/` основного репозитория, вне Contributor SOURCE. Source drift, изменённые receipts, незаявленные зависимости и неполные профили приводят к отказу.

ZIP записывается один раз на томе назначения и проверяется до публикации. Готовый файл получает итоговое имя через эксклюзивную ссылку (`publication: same-inode`) или переименование без замены (`publication: exclusive-rename`). Если обе операции несовместимы с томом, экспорт отказывается, а не записывает весь архив повторно.

При экспорте PLAYER упаковщик берёт размеры и SHA-256 игровых файлов из уже выполненной полной проверки импортёром, не перечитывая их сразу второй раз. Готовый ZIP всё равно проверяется по CRC и SHA-256, а входное дерево независимо проверяется ещё раз перед публикацией.

Windows системные DLL и API sets являются требованиями ОС. Поставляемые `SDL2.dll`, `libc++.dll`, `libunwind.dll`, `libwinpthread-1.dll` берутся из проверенного комплекта; Vulkan renderer связан статически. Проверка PE imports не является GPU/audio/gameplay-тестом.

## Лицензии

В SOURCE интерфейс Vulkan между C++ и Rust находится в `upstream/runtime/core/engine/vulkan/include/at1/vulkan.h`. Список зависимостей рендерера для уведомлений берётся из `Cargo.lock` того же ядра.

В PLAYER входят лицензии рантайма, IPU, SDL2, LLVM/MinGW и шрифтов. В `--vulkan-notices` передайте проверенные `LICENSE.MIT`, `LICENSE.APACHE` и `NOTICE` с текстами лицензий заголовка и зависимостей из `upstream/runtime/core/engine/vulkan/Cargo.lock`. Экспортёр проверяет наличие и непустое содержимое этих трёх файлов.

## Сборка из архива

В Git-дереве полный порядок сборки описан в [SOURCE-BUILD.md](../../SOURCE-BUILD.md). Для проверки самого SOURCE ZIP запустите `python3 tools/verify_ru_source_build.py --help` в подготовленном Windows/WSL окружении. Нужны исходный ZIP (`--source-archive FILE`) и собственный matching ELF (`--elf FILE`). Verifier принимает `--source-archive`, заново собирает EE-переводчик и компилирует полный native-профиль из проверенного raw-перевода. Windows CI использует тот же компилятор. PLAYER содержит одну запись `diagnostics/build/at1-native-compilation.json`; её обязательный состав включает FMV, UI, ресурсы, звук и окончательную сборку screen-пути. Отдельных промежуточных generated-каталогов и receipt-файлов этапов нет.

Проверенный архив означает согласованную структуру и происхождение файлов. Приёмка запуска, JP/RU, настроек, изображения, звука и сохранений выполняется отдельно на этой же собранной ревизии.
