# Сборка Windows PLAYER

Профиль **at1-native-pc-v1** собирает ArTonelico.exe (Windows x64, SDL2, Vulkan 1.3+). Нужен японский retail boot.elf SLPS-25604. Полный запуск требует [импорта игровых данных](docs/content/resources/component-data-format.md).

Игровой C++ генерируют eerecomp и [единый native-компилятор](tools/native_compilation.py), который вызывается из [драйвера](tools/build_windows.py). Правьте генератор, адаптеры в native/ или upstream/runtime/. После изменения состава исходников выполните **python `tools/native_sources.py` --check**. [Карта кода](docs/PROJECT_MAP.md) · [Авторинг UI](docs/ui/ui-authoring.md)

## Рабочие каталоги

Выделите новый каталог вне checkout для каждого задания. Держите SDK и постоянный кэш отдельно. `tests/run_portable.py` --output готовит рабочие каталоги автоматически.

```sh
set -e
AT1_WORK=/absolute/new-at1-work
mkdir "$AT1_WORK" "$AT1_WORK/run" "$AT1_WORK/obj" "$AT1_WORK/out"
export AGENT_RUN_DIR="$AT1_WORK/run" AGENT_OBJ_DIR="$AT1_WORK/obj" AGENT_OUT_DIR="$AT1_WORK/out"
```

## Windows из WSL

Подготовьте Linux translator, Windows llvm-mingw, CMake, Ninja, SDL2 и Windows interop. Соберите translator командой **python3 `tools/build_local_translator.py`** и передайте путь из результата. Скрипту нужен Linux Ninja (--ninja PATH). --runtime позволяет указать другое runtime-дерево и сохранить кэш build/local-translator.

```sh
python3 tools/build_windows.py \
  --runtime /absolute/project/upstream/runtime \
  --translator /absolute/toolchain/eerecomp \
  --elf /absolute/game-data/boot.elf \
  --generated /absolute/new-generated \
  --destination /absolute/new-windows-build \
  --sdk-root /absolute/toolchains
```

| Параметр | Назначение |
|---|---|
| --generated, --destination | Новые пути для этого запуска. Готовая сборка публикуется целиком. Для путей WSL builder исключите % и переносы строк |
| --sdk-root, AT1_SDK_ROOT | Корень закреплённого SDK |
| --cmd, AT1_WINDOWS_CMD | Путь к cmd.exe при отсутствии в PATH |
| AT1_WINDOWS_POWERSHELL | Путь к powershell.exe для публикации на Windows-том |

## Сборка Vulkan renderer

Нужны Rust 1.93+, libclang, glslangValidator и spirv-val. Инструменты обнаруживаются через PATH, VULKAN_SDK или AT1_GLSLANG/AT1_SPIRV_VAL. При отдельном libclang задайте LIBCLANG_PATH и при необходимости BINDGEN_EXTRA_CLANG_ARGS. Для x86_64-pc-windows-gnu требуется host dlltool (AT1_VK_DLLTOOL). CMake собирает at1_vulkan или получает архив от builder. Cargo встраивает проверенный SPIR-V, feature shader-fixtures добавляет тестовые шейдеры. Версии Rust-зависимостей закреплены в [Cargo.lock](upstream/runtime/engine/vulkan/Cargo.lock).

Минимум для устройства — Vulkan 1.3, synchronization2, timeline semaphores, dynamic rendering, maintenance4. Vulkan 1.4 или maintenance5 дают inline SPIR-V. Выбор устройства и поверхности определён в [device.rs](upstream/runtime/engine/vulkan/src/device.rs) и [wsi.rs](upstream/runtime/engine/vulkan/src/wsi.rs).

```sh
python tools/build_vulkan.py --sdk build/vulkan-sdk
export AT1_LINUX_VULKAN_ROOT="$PWD/build/vulkan-sdk"
python tests/rendering/source_memory/run_vulkan_compute_order.py --backend vulkan-cpu
```

Windows fixtures используют AT1_WINDOWS_CXX и AT1_VULKAN_ROOT. [Пиксельный runner](tests/rendering/vulkan/run_vulkan_pipeline.py) принимает пути к llvm-mingw и библиотеке. Для C++ runtime нужен Clang с C++20. Для отдельной сборки C++-обвязки сконфигурируйте **cmake -S upstream/runtime/engine -B /absolute/new-engine-build -DCMAKE_BUILD_TYPE=Release** и соберите **cmake --build /absolute/new-engine-build --target at1_engine**.

## Повторная сборка

| Управление | Поведение |
|---|---|
| --cache-dir PATH | Постоянный Ninja workspace. По умолчанию SDK_ROOT/at1-build-cache. Для NTFS используйте, например, /mnt/c/at1-build-cache. Путь должен быть без пробелов и shell-метасимволов |
| --no-build-cache | Свежий AGENT_OBJ_DIR |
| --jobs N | Переопределяет CMAKE_BUILD_PARALLEL_LEVEL. По умолчанию builder учитывает CPU и RAM |

Кэш повторно использует точные совпадения ELF, translator, входов этапов и toolchain. Исходный EE-перевод допускается один раз, все native-преобразования составляют одну компиляцию; итоговые generated-файлы связаны единой записью `at1-native-compilation.json`. Неизменные файлы сохраняют mtime и объекты Ninja. Rust dependencies Windows используют at1-vulkan-target/shared-v1. Для диагностики сохраните build-receipt.json с jobs, build_workspace, translation_cache, native_stage_cache_hits и timings. Кэш удаляйте после остановки сборок.

Внутри одной компиляции AOT повторно использует SHA-256 только для того же неизменяемого буфера с тем же именем. Чтение с диска и восстановление изменённых файлов из кэша требуют новой проверки байтов. Время подготовки исходников измеряйте отдельно от сборки PLAYER: при смене версии `eerecomp` сравнивайте секции `input` и `output` в `at1-native-compilation.json`, а не хеш всего отчёта. Отчёт привязан и к самому генератору.

При `--jobs N` с N > 1 генерация C++ и сборка Vulkan идут одновременно. Cargo получает N-1 заданий, затем Ninja собирает PLAYER с полным лимитом N. При `--jobs 1` этапы выполняются последовательно. В `build-receipt.json` поле `timings.vulkan_seconds` показывает полное время сборки Vulkan, а `timings.vulkan_wait_seconds` учитывает только ожидание её завершения после генерации. Время параллельных этапов нельзя складывать.

PLAYER компилирует реализацию отложенных записей RAM в `memory.cpp`. После изменения `projected_ram.hpp` Ninja пересобирает этот объект и перелинковывает PLAYER. Изменения общих интерфейсов в `memory.hpp` по-прежнему требуют пересборки потребителей. Для независимых CPU-тестов без библиотеки движка те же определения подключаются inline.

Игровые модули камеры, анимации и расчёта кадров получают частоту EE, текущее время и период строки через `ps2/ee_clock.hpp`. Правки заголовков `ps2/system.hpp` и `ps2/scripted_input.hpp` больше не требуют перекомпиляции этих модулей. Изменение `ps2/ee_clock.hpp` по-прежнему пересобирает потребителей часов.

При правке только C++-потребителя этапа `screen`, например `native/at1_widescreen.cpp`, компилятор повторно использует результат преобразования и записывает актуальные хеши исходников в `module_sources`. Изменение самого преобразования или входных модулей по-прежнему требует его выполнения. Зависимости C++ проверяет Ninja.

## ThinLTO и PGO

Builder и Windows CI используют --lto off по умолчанию. --lto thin выделяет отдельный workspace и требует совместимые Clang и LLVM. Точность и -ffp-contract=off сохраняются.

1. Соберите с **--pgo-generate /absolute/persistent/profiles**. Запишите поле, меню, диалоги, бой, эффект и переход. Закройте игру штатно. На другом ПК задайте LLVM_PROFILE_FILE.
2. Объедините .profraw через llvm-profdata из того же LLVM. Пример команды **llvm-profdata.exe merge -o campaign.profdata C:/at1-profiles/**.
3. Соберите с **--pgo-use /absolute/campaign.profdata --lto thin**. Builder проверяет SHA-256 и счётчики. Сравните с базой отдельным прогоном того же маршрута.

В CMake один режим задают AT1_LTO, AT1_PGO_GENERATE, AT1_PGO_USE и необязательный AT1_PGO_SHA256. Храните профили вне поставки. [Clang PGO](https://clang.llvm.org/docs/UsersManual.html#profile-guided-optimization) · [ThinLTO](https://clang.llvm.org/docs/ThinLTO.html)

## Привязка исходников и кэш

Чистое Git-дерево получает scoped source inventory из checkout. Для изменённого дерева создайте snapshot вне upstream/runtime.

```sh
python3 tools/source_tree_binding.py snapshot \
  --root upstream/runtime --output /absolute/new-runtime-binding.json
```

Передайте его как --source-binding сборщику или --runtime-binding упаковщику. at1-source-tree-v1 связывает HEAD, область, SHA-256 и diff. После правок обновите snapshot, а после удаления или перемещения runtime-файла зафиксируйте новую базу. [API](tools/source_tree_binding.py)

## CI и сборка из SOURCE

В приватном Windows CI укажите полный SHA. [Параметры, кэш и артефакты](docs/build/windows-runtime-ci.md). Для Contributor SOURCE подготовьте собственный matching ELF и готовый WSL toolchain. Verifier повторяет native-компиляцию и C++ compile closure из извлечённого SOURCE.

```sh
python tools/verify_ru_source_build.py --source-archive "$SOURCE_ZIP" --elf "$ELF"
```

[Упаковка SOURCE/PLAYER](docs/build/portable-package.md) · [Проверки компонентов](docs/testing/portable-validation.md) · [Приёмка PLAYER](docs/testing/native-player-baseline.md)
