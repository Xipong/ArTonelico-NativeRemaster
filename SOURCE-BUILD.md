# Сборка единственного native PC player

Поддерживается один полный профиль `at1-native-pc-v1`: **SDL2 + нативный Vulkan 1.3+ + встроенный `ArTonelico.exe`**. Исходники runtime находятся в `upstream/runtime`; общий список обязательных преобразований — `NATIVE_TRANSFORMS` в `tools/build_windows.py`.

`eerecomp` и `vurecomp` работают на этапе сборки. Готовый runtime не компилирует EE/VU-код во время игры: для EE используются AOT-модули, VU0 сохраняет AOT и интерпретатор для игровой логики. Графический VU1 заменён нативной HiP-сценой и GPU-шейдерами. `game-data/disc.at1layout` и файлы компонентов нужны для запуска; для создания каталога установки используется исходный ISO. [Какие части оригинального runtime ещё используются](docs/build/native-only-pipeline.md).

## Канонические исходники

Native-адаптеры компилируются напрямую из `native/`; runtime-only код
редактируется на месте в `upstream/runtime`. Не восстанавливайте старые копии
и не создавайте symlinks. Проверка владения исходниками:

```sh
python tools/native_sources.py --check
```

Для UI layouts и resource manifest сначала выполните их штатную регенерацию.
Build/package используют общий mapping канонических исходников и сохраняют область binding.

## Windows CI

Workflow `.github/workflows/windows-runtime.yml` запускается вручную в приватном репозитории для точного 40-символьного commit SHA. Он использует `tools/ci_windows_runtime.py`: подготавливает закреплённые SDK, проверяет retail ELF, собирает translator, применяет полный граф преобразований, компилирует и линкует встроенный player, проверяет PE-зависимости и `--help`, затем сохраняет runtime artifact.

SDK и проверенные notices сохраняются отдельным `actions/cache`. Другой кэш сохраняет исходники в постоянных путях, объектные файлы и зависимости Ninja между ревизиями. Ключ восстановления общий для совместимого SDK; каждый успешный запуск сохраняет новое состояние. Translator и player имеют отдельные постоянные build-каталоги, поэтому конфигурация translator не удаляет игровые цели из графа player. Изменения текущего checkout синхронизируются до компиляции; SHA в receipt всегда относится к запрошенному checkout.

Поле `build_jobs` можно оставить пустым: число потоков выбирается по доступным CPU и памяти. `cold_build` включает полную пересборку объектов, сохраняя скачанные SDK. В summary workflow и `build-receipt.json` видны попадания в кэш, число потоков и длительности этапов.

Это сборка runtime и проверка запуска интерфейса командной строки. Полный игровой каталог не включается; GPU/gameplay-приёмка в CI не выполняется. Готовый artifact нельзя считать полноценным PLAYER без данных и последующей упаковки.

## Рабочие каталоги

Из корня checkout подготовьте отдельный каталог для конкретного запуска.
Windows builder и часть диагностических fixtures используют три явных
переменных окружения; внешние `agent-storage` и `agent-python` не входят
в репозиторий и не нужны для этой подготовки:

```sh
set -e
AT1_WORK=/absolute/new-at1-work
mkdir "$AT1_WORK" "$AT1_WORK/run" "$AT1_WORK/obj" "$AT1_WORK/out"
export AGENT_RUN_DIR="$AT1_WORK/run"
export AGENT_OBJ_DIR="$AT1_WORK/obj"
export AGENT_OUT_DIR="$AT1_WORK/out"
```

Выберите новое имя вне checkout; родитель каталога должен существовать.
`run` содержит изолированные временные данные, `obj` — промежуточную
компиляцию, `out` — результаты этого запуска. SDK и постоянный build cache
храните отдельно. Параллельные задачи получают разные каталоги. Для
`tests/run_portable.py` достаточно `--output`: runner сам создаёт окружение
каждого модуля.

## Существующее окружение Windows/WSL

`tools/build_windows.py` использует Linux translator и Windows llvm-mingw/CMake/Ninja через WSL interop. Передайте пути явно. SDK задаётся `--sdk-root PATH` либо `AT1_SDK_ROOT`:

```sh
python3 tools/build_windows.py \
  --runtime /absolute/project/upstream/runtime \
  --translator /absolute/toolchain/eerecomp \
  --elf /absolute/game-data/boot.elf \
  --generated /absolute/new-generated \
  --destination /absolute/new-windows-build \
  --sdk-root /absolute/toolchains
```

Драйвер использует [подготовленные рабочие каталоги](#рабочие-каталоги). `--generated` и `--destination` не должны содержать предыдущую сборку. **Объекты компиляции при этом сохраняются автоматически** в `SDK_ROOT/at1-build-cache`, вне временных каталогов агента. Следующий запуск той же команды с новыми выходными путями использует этот кэш. Схема SDK и закреплённые версии проверяются в драйвере: llvm-mingw, Windows CMake/Ninja и SDL2. Графическая библиотека собирается из `upstream/runtime/engine/vulkan` через Cargo с закреплённым `Cargo.lock`; нужны Rust 1.93+, Windows GNU target и libclang. Это не команда для обычного Linux-компилятора без Windows interop. При публикации `--destination` на Windows-диск WSL также нужен `powershell.exe` из `PATH` либо `AT1_WINDOWS_POWERSHELL`. Готовый каталог передаётся одной операцией и не заменяет занятый путь.

Если Windows PATH не доступен из WSL, передайте путь к `cmd.exe` через
`--cmd PATH` или `AT1_WINDOWS_CMD`. Иначе builder ищет `cmd.exe` в PATH;
расположение Windows-тома не зашито в проект.

## Сборка Vulkan renderer

Для сборки подготовленных Vulkan shader programs нужны **host** `glslangValidator` и `spirv-val` (Linux/WSL: `glslang-tools`, `spirv-tools`; Windows: Vulkan SDK). Cargo компилирует GLSL, оптимизирует и валидирует SPIR-V, проверяет привязки и встраивает слова в библиотеку. Инструменты ищутся через `AT1_GLSLANG` / `AT1_SPIRV_VAL`, `VULKAN_SDK` или PATH; их не нужно поставлять с игрой. Все игровые программы, включая World, Screen, Field, HiP, Canvas, эффекты и UI, загружаются из конечного реестра готовых программ. Тестовые программы собираются только с feature `shader-fixtures`; игровой бинарник их не содержит.

Рендерер использует Rust + `ash`, подготовленный при сборке SPIR-V и `gpu-allocator` из
[`upstream/runtime/engine/vulkan/Cargo.lock`](upstream/runtime/engine/vulkan/Cargo.lock). Игровой C++ обращается к
нативным командам Vulkan через внутренний интерфейс C++/Rust в
[`upstream/runtime/engine/vulkan/include/at1/vulkan.h`](upstream/runtime/engine/vulkan/include/at1/vulkan.h).
Объявления Vulkan API предоставляет закреплённый `ash`; отдельные C/C++ заголовки Khronos для сборки не нужны.
Loader и устройство должны поддерживать Vulkan 1.3 или новее. Используются
synchronization2, timeline semaphores, dynamic rendering и maintenance4.
При доступности выбирается Vulkan 1.4; maintenance5 ускоряет создание pipeline
через inline SPIR-V, а без него используются кешируемые `VkShaderModule`.
Оконный вывод использует present fences и release images при наличии
согласованной пары KHR либо EXT surface/swapchain maintenance1. Без неё работает
обычный `VK_KHR_swapchain` с семафорами на изображение и отложенным удалением
старых поколений. Patch-номер драйвера не приравнивается к версии заголовков.
Точный набор обязательных возможностей проверяет
[`device.rs`](upstream/runtime/engine/vulkan/src/device.rs), доступность форматов и режимов поверхности —
[`wsi.rs`](upstream/runtime/engine/vulkan/src/wsi.rs). Отсутствие нужных возможностей даёт явный отказ
инициализации. Других графических backend в PLAYER нет.
Windows-драйверы автоматически собирают статический `at1_vulkan` из текущего
исходника и сохраняют хеш библиотеки и `Cargo.lock` в build receipt.
`ash` и совместимый upstream `gpu-allocator` закреплены точными Git revisions
в Cargo, включая транзитивный `ash` аллокатора. Сборка не использует плавающие
ветки; packaging проверяет исходную metadata и тексты лицензий по SHA-256.

Для Linux GPU-проверок (нужны Rust, libclang и Vulkan-драйвер):

```sh
python tools/build_vulkan.py --sdk build/vulkan-sdk
export AT1_LINUX_VULKAN_ROOT="$PWD/build/vulkan-sdk"
python tests/rendering/source_memory/run_vulkan_compute_order.py --backend vulkan-cpu
```

Для Windows/WSL установите Rust target `x86_64-pc-windows-gnu` и host-версию
`llvm-dlltool` или `x86_64-w64-mingw32-dlltool` (можно задать `AT1_VK_DLLTOOL`).
Cargo собирает статический архив без запуска Windows linker. Окончательную
линковку выполняет штатный llvm-mingw builder. Сборщик находит target CRT
headers рядом с llvm-mingw. Настройте `LIBCLANG_PATH` и при необходимости
`BINDGEN_EXTRA_CLANG_ARGS`, если host libclang установлен отдельно. CMake при
обычной сборке самостоятельно вызывает Cargo. Драйверы с постоянным кэшем
передают уже собранный архив.

Для пиксельных проверок на Windows передайте путь к статической библиотеке рендерера и к
llvm-mingw в `tests/rendering/vulkan/run_vulkan_pipeline.py`.
Параметр `--backend` принимает только `vulkan`.

## Быстрые повторные сборки

Для правок HUD и боевой типографики используйте `python tools/ui_layout.py set <ID> <поле>=<значение>`:
команда обновляет `config/ui-layout.json` и единственный заголовок
`native/at1_ui_layout_data.hpp`. После ручной правки JSON выполните
`python tools/ui_layout.py generate`. Сборка отклоняет устаревший заголовок
и возвращённое runtime-зеркало до компиляции.
[Каталог параметров, сетки и предпросмотр](docs/ui/ui-authoring.md).

Собрать или переиспользовать Linux-версию `eerecomp` отдельно от Windows-графа:

```sh
translator=$(python3 tools/build_local_translator.py) || exit 1
# Передайте --translator "$translator" в приведённую выше команду.
```

Нужен Linux Ninja; если его нет в `PATH`, укажите `--ninja /path/to/ninja`. Отдельный кэш находится в `build/local-translator` постоянного checkout. Для сборки из временного checkout вызовите скрипт из постоянного и передайте `--runtime /path/to/checkout/upstream/runtime`. Не создавайте отдельный кэш на каждую ревизию. Команда печатает путь к неизменяемому бинарнику: параллельная сборка другой ревизии не заменит его. Windows-драйвер по-прежнему привязывает бинарник по SHA-256.

В постоянном workspace находятся исходники runtime/native, итоговый generated C++, объекты обеих библиотек, `.ninja_log` и `.ninja_deps`. Файл с одинаковыми байтами не переписывается. Изменённый файл получает новое время изменения даже при старой дате исходника; удалённый файл исчезает из снимка. CMake/Ninja определяют, какие объекты и зависимости нужно обновить.

| Изменение | Что делает повторная сборка |
| --- | --- |
| Исходники не изменились, временная папка предыдущего агента удалена | Использует сохранённые объекты игры и runtime |
| Один C++-файл runtime | Перекомпилирует этот файл и необходимые зависимые цели |
| GLSL-шейдер | Пересобирает и проверяет SPIR-V и метаданные в Rust-библиотеке |
| Один generated game unit | Перекомпилирует изменённый unit |
| Общий заголовок или compile flags | Ninja пересобирает затронутые объекты; изменение общего ABI может потребовать большую пересборку |
| Другой компилятор или CMake/Ninja | Выбирается отдельный workspace |

Первая сборка в новом workspace всё ещё компилирует весь код. Сырые результаты перевода ELF сохраняются в одном проверяемом снимке workspace: при совпадении байтов eerecomp, ELF, bootstrap entries, аргументов и настроек codegen повторный перевод не запускается. Повреждённый или несовместимый снимок пересоздаётся. После первого прогона WSL и CI сохраняют файлы, изменённые каждым native-преобразованием, его отчёт и входную привязку. Следующая сборка сверяет ELF, Python, инструменты, профили, полный состав входного каталога и исходники адаптеров из отчёта. При совпадении сборщик восстанавливает отдельное дерево и проверяет SHA-256 каждого файла. Изменение кода рендера вне этих зависимостей позволяет переиспользовать все этапы. Несовместимый или повреждённый этап выполняется заново. В отчёте WSL список попаданий находится в `native_stage_cache_hits`, в CI — в `build_cache.native_stage_hits`. Флаг `--no-build-cache` отключает это переиспользование.

Windows renderer использует единый `at1-vulkan-target/shared-v1` в SDK-кэше WSL вместо отдельной компиляции зависимостей Rust для каждого checkout. Перед Cargo исходники crate синхронизируются под блокировкой в стабильное место, неизменившиеся файлы сохраняют mtime; байты исходников сверяются до и после сборки.

Управление скоростью и кэшем:

- Без `--jobs` используется доступное число CPU с ограничением по памяти. Явный `--jobs N` имеет приоритет; также поддержан `CMAKE_BUILD_PARALLEL_LEVEL`. Если старый скрипт передаёт `--jobs 2`, уберите этот аргумент для автоматического выбора.
- `--cache-dir /absolute/persistent-cache` задаёт другое постоянное место. Не помещайте его внутрь `AGENT_*`, generated или destination: эти каталоги относятся к одному запуску. Для компиляции с Windows-диска можно выбрать, например, `--cache-dir /mnt/c/at1-build-cache`; это переносит compiler workspace с WSL UNC-пути на NTFS. Путь WSL builder должен быть без пробелов и shell-метасимволов, как и его существующие build-пути.
- `--no-build-cache` отключает постоянный Ninja workspace и повторное использование перевода ELF и использует свежий каталог `AGENT_OBJ_DIR`.
- Кэш можно удалить, когда сборки остановлены: следующий запуск автоматически создаст его заново. Для обновления исходников очищать его не нужно.

В рамках одного запуска PLAYER неизменившиеся между этапами AOT файлы повторно не разбираются на директивы `#include`. Их содержимое всё равно перечитывается и проверяется SHA-256, а зависимости разрешаются заново для каждого снимка и перед публикацией.

Обычная WSL-сборка конфигурирует CMake один раз в рабочем каталоге Ninja; на стабильном диске Windows (например, `/mnt/c`) сохраняет также `CMakeCache.txt`, а при UNC pushd обновляет его как раньше. План фиксируется перед компиляцией и сверяется перед публикацией.

В `build-receipt.json` записываются `jobs`, `build_workspace`, `translation_cache` (hit/miss/disabled) и `timings`: ожидание блокировок, генерация, синхронизация, планирование, компиляция и публикация. Строка `[build-cache]` показывает путь и состояние warm/cold. Блокировка Windows drive mapping сохранена: два одновременных WSL-сборщика могут ждать друг друга; время ожидания теперь видно отдельно.

Для полного runtime нужен Clang C++20: VU использует его встроенные vector operations. CMake требует SDL2/Vulkan при сборке player и отклоняет удалённый browser backend. Отдельный native engine остаётся доступен как библиотека:

```sh
cmake -S upstream/runtime/engine -B /absolute/new-engine-build -DCMAKE_BUILD_TYPE=Release
cmake --build /absolute/new-engine-build --target at1_engine
```

Сборка библиотеки `at1_engine` не создаёт полный player.

## ThinLTO и профиль игровой нагрузки

Оба штатных Windows-драйвера (`build_windows.py` и `ci_windows_runtime.py`) принимают `--lto thin`. Это тот же embedded PLAYER и тот же граф нативных преобразований. ThinLTO оптимизирует связи между объектами engine, runtime, игрового AOT и host; translator и внешние SDL/Vulkan остаются отдельными инструментами и зависимостями. Нужны совместимые Clang, LLVM archiver/ranlib и linker. CMake проверяет компиляцию и линковку выбранной конфигурации до большой сборки. В ручном Windows workflow доступен параметр `link_optimization: thin`.

Обычная конфигурация по умолчанию остаётся `--lto off`; её прежний постоянный кэш сохраняется. ThinLTO получает отдельный workspace. Ни один режим не добавляет `fast-math` или `march=native`; существующий `-ffp-contract=off` сохраняется.

Для PGO используются реальные прогоны обычной игры:

1. К обычному вызову builder добавь `--pgo-generate /absolute/persistent/profiles` (при необходимости вместе с `--lto thin`). Полученный PLAYER записывает LLVM `.profraw` после нормального завершения. Путь должен быть доступен Windows; в WSL его переводит тот же `winpath`, что и остальные входы сборки. `LLVM_PROFILE_FILE` позволяет выбрать место записи при запуске на другом ПК. Счётчики атомарные, чтобы потоки игры, рендера и аудио не теряли обновления; инструментация имеет накладные расходы и не предназначена для замера итогового FPS.
2. Пройди репрезентативные участки с отдельными тестовыми сохранениями: поле, меню/диалоги, бой и тяжёлые эффекты, загрузку/переходы. Объедини результаты **`llvm-profdata` из той же версии LLVM**, например на Windows: `llvm-profdata.exe merge -o campaign.profdata C:/at1-profiles/`. Не добавляй профили в Git или в PLAYER/SOURCE.
3. Новую сборку создай с `--pgo-use /absolute/campaign.profdata --lto thin`. Драйвер записывает SHA-256 профиля, создаёт неизменяемую копию для компиляции и отделяет её объекты от обычной и инструментированной сборок. Замена профиля по прежнему пути тоже меняет ключ кэша. Изменившийся во время сборки профиль, несовместимый архив игровых объектов или устаревшие счётчики функций останавливают сборку; тихого выпуска обычного EXE под меткой PGO нет.
4. Сравни именно эту сборку на одинаковом вводе без инструментирования и GPU readback. Прирост ThinLTO/PGO не задаётся самим флагом: его подтверждают время CPU и интервалы новых кадров на игровом маршруте.

Для прямого CMake доступны `AT1_LTO=thin`, `AT1_PGO_GENERATE=<directory>` и `AT1_PGO_USE=<file.profdata>`. Generation/use взаимоисключающие. Даже при прямой сборке изменение байтов профиля инициирует перекомпиляцию; источник профиля не должен меняться во время работающей сборки. Необязательный `AT1_PGO_SHA256` задаёт ожидаемый digest. Компилятор, который принимает, но игнорирует параметры PGO, отклоняется проверкой profiling runtime и неверного профиля.

Описание форматов и ограничений: [Clang PGO](https://clang.llvm.org/docs/UsersManual.html#profile-guided-optimization), [ThinLTO](https://clang.llvm.org/docs/ThinLTO.html).

## Привязка исходников и кэш

Чистый Git runtime получает полный scoped source inventory автоматически. Для изменённого дерева создайте новый snapshot вне `upstream/runtime` и передайте его явно:

```sh
python3 tools/source_tree_binding.py snapshot \
  --root upstream/runtime --output /absolute/new-runtime-binding.json
```

Builder принимает его через `--source-binding`, exporter — через `--runtime-binding`.
Проверить привязку отдельно: `python3 tools/source_tree_binding.py check --root upstream/runtime --binding /absolute/new-runtime-binding.json`.

`at1-source-tree-v1` связывает полный Git HEAD, prefix поддерева, SHA-256
каждого исходного файла и scoped binary diff. `manifest_sha256` идентифицирует
канонический JSON, но не является цифровой подписью. Привязка включает tracked
и nonignored untracked обычные файлы. Неполный inventory, лишний файл,
изменение входов во время чтения, symlink, submodule и конфликтующий index
вызывают отказ. Удаление или перемещение runtime-файла требует новой
зафиксированной базы, а не правки старой квитанции. Снимок не перезаписывается
и не меняет Git index.

Канонический API — `capture()` / `validate()` в
[tools/source_tree_binding.py](tools/source_tree_binding.py); проверка —
`python3 -m unittest discover -s tests/build_tools -p test_source_tree_binding.py`.
Snapshot подтверждает конкретное дерево; старую квитанцию нельзя использовать
для другого бинарника.


Для прямых Windows GPU fixtures явно задайте `AT1_WINDOWS_CXX` на
Windows-компилятор и `AT1_VULKAN_ROOT` на SDK рендерера. Общий helper
`tests/vulkan_test_support.py` разрешает эти пути; он не доказывает наличие
драйвера или доступность физического GPU. Linux fixtures используют
отдельный `AT1_LINUX_VULKAN_ROOT`.

## Данные и SOURCE ZIP

Git checkout содержит `game-data/boot.elf` и некоторые небольшие ресурсы; SOURCE ZIP исключает retail ELF, сгенерированный игровой C++, оригинальные данные и переводные payloads. Для сборки из SOURCE нужен свой точный ELF и поддержанное окружение. Полный запуск требует matching `game-data`, подготовленного [импортом компонентов](docs/content/resources/component-data-format.md).

`tools/verify_ru_source_build.py --source-archive FILE --elf FILE` проверяет текущий SOURCE, применяет весь `NATIVE_TRANSFORMS` и собирает новую compile closure без старых game/runtime archives и постоянного Ninja workspace. Она выбирает доступный параллелизм автоматически; `--jobs N` задаёт его явно. Проверка использует то же подготовленное Windows/WSL окружение и `AGENT_*` каталоги; `--help` перечисляет остальные параметры.

Стадия `fmv` идёт сразу после `widescreen` и до `resource`: она принимает точный `unit_0013.cpp` после `fastboot → widescreen` и проверяет retail ELF, отображение `PT_LOAD` и три исходных opcode. Вставки `arm` / `ready` / `finish` сохраняют исходные инструкции, включая прежний `movie_packet()` в `0014D554`. Отдельный `at1-fmv-instrumentation.json` фиксирует входные/выходные хеши и позиции вызовов, не меняя формат или обратные проверки widescreen.

[Упаковка SOURCE/PLAYER](docs/build/portable-package.md) · [Проверки компонентов](docs/testing/portable-validation.md) · [Границы native pipeline](docs/build/native-only-pipeline.md)
