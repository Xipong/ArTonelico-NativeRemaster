# Сборка Windows PLAYER

Профиль **at1-native-pc-v1** собирает ArTonelico.exe (Windows x64, SDL2, Vulkan 1.3+). Нужен японский retail boot.elf SLPS-25604. Полный запуск требует [импорта игровых данных](docs/content/resources/component-data-format.md).

Игровой C++ генерируют eerecomp и [единый native-компилятор](tools/native_compilation.py), который вызывается из [драйвера](tools/build_windows.py). Исправляйте транслятор EE в TurboKurwaTwinEngine, а игровые преобразования и адаптеры — в AT. [Как определить владельца](AGENTS.md#граница-at-moe-и-turbokurwatwinengine). После изменения состава исходников выполните `python tools/native_sources.py --check`. [Карта кода](docs/PROJECT_MAP.md) · [Авторинг UI](docs/ui/ui-authoring.md)

После клонирования выполните `git submodule update --init upstream/runtime/core`.
Подмодуль [TurboKurwaTwinEngine](https://github.com/Xipong/TurboKurwaTwinEngine) содержит компилятор EE, общую часть устройств, NativeScene и Vulkan.
При смене ревизии обновляйте его той же командой. Для сборки SOURCE из архива Git не нужен,
проверенные исходники ядра уже разложены в этом каталоге. Версия формата состояний,
владельцы VIF и IOP, проекция, профиль материалов и игровые хуки остаются в адаптере.

## Рабочие каталоги

Выделите новый каталог вне checkout для каждого запуска (не один на весь swarm). Держите SDK, исходный game-data и постоянный кэш отдельно, не помещайте результаты в их деревья. `tests/run_portable.py --output` готовит рабочие каталоги автоматически.

```sh
set -e
AT1_WORK=$(mktemp -d "${TMPDIR:-/tmp}/at1-work.XXXXXXXX")
mkdir "$AT1_WORK/run" "$AT1_WORK/obj" "$AT1_WORK/out"
export AGENT_RUN_DIR="$AT1_WORK/run" AGENT_OBJ_DIR="$AT1_WORK/obj" AGENT_OUT_DIR="$AT1_WORK/out"
```

## Нативная Windows

Для checkout в `projects/<проект>` общий SDK по умолчанию находится в соседнем с `projects` каталоге `toolchains`. Для другой структуры задайте `AT1_SDK_ROOT` или передайте `--sdk-root` обоим скриптам. Нужны Windows llvm-mingw, CMake, Ninja, SDL2 и инструменты Vulkan ниже. Точные пути внутри SDK указаны в [windows_toolchain.py](tools/windows_toolchain.py).

Пример PowerShell из корня проекта. Укажите в `AT1_ELF` полный путь к `boot.elf`. Если изолированный запуск уже задал `AGENT_RUN_DIR`, `AGENT_OBJ_DIR` и `AGENT_OUT_DIR`, пропустите создание каталогов.

```powershell
$env:PYTHONUTF8 = '1'
$env:AGENT_RUN_DIR = Join-Path $env:TEMP ("at1-" + [guid]::NewGuid())
$env:AGENT_OBJ_DIR = Join-Path $env:AGENT_RUN_DIR 'obj'
$env:AGENT_OUT_DIR = Join-Path $env:AGENT_RUN_DIR 'out'
New-Item -ItemType Directory -Path $env:AGENT_OBJ_DIR,$env:AGENT_OUT_DIR | Out-Null

$translator = python tools/build_local_translator.py
if ($LASTEXITCODE) { throw 'eerecomp build failed' }
python tools/build_windows.py --runtime upstream/runtime --translator $translator `
  --elf $env:AT1_ELF --generated "$env:AGENT_OBJ_DIR/generated" `
  --destination "$env:AGENT_OUT_DIR/windows-build"
if ($LASTEXITCODE) { throw 'PLAYER build failed' }
```

`build_local_translator.py` собирает только `eerecomp.exe` и выводит его путь. В Windows `build_windows.py` использует `cmd.exe` без WSL. Для Cargo автоматически подхватываются `at1-rust-1.97.1/{bin,cargo,lib,libclang}` и `at1-offline-shader-tools` под корнем SDK, если они есть. Для `x86_64-pc-windows-gnu` нужен и компонент `rust-mingw` той же версии: LLVM-MinGW предоставляет `dlltool`, но не `libgcc` для сборочных скриптов Rust. Явные настройки Cargo, libclang и шейдеров имеют приоритет.

## Windows из WSL

Подготовьте Linux translator, Windows llvm-mingw, CMake, Ninja, SDL2 и Windows interop. Соберите translator командой **python3 `tools/build_local_translator.py`** и передайте путь из результата. Скрипту нужен Linux Ninja (--ninja PATH). --runtime позволяет указать другое runtime-дерево и сохранить кэш build/local-translator. Для чистых CPU/AOT-fixtures Windows SDK не нужен: [проверки](docs/testing/portable-validation.md#когда-нужен-aot).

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

Нужны Rust 1.93+, libclang, glslangValidator и spirv-val. Инструменты обнаруживаются через PATH, VULKAN_SDK или AT1_GLSLANG/AT1_SPIRV_VAL. При отдельном libclang задайте LIBCLANG_PATH и при необходимости BINDGEN_EXTRA_CLANG_ARGS. Для x86_64-pc-windows-gnu требуется host dlltool (AT1_VK_DLLTOOL). CMake собирает at1_vulkan или получает архив от builder. Cargo встраивает проверенный SPIR-V, feature shader-fixtures добавляет тестовые шейдеры. Версии Rust-зависимостей закреплены в [Cargo.lock](upstream/runtime/core/engine/vulkan/Cargo.lock).

Минимум для устройства — Vulkan 1.3, synchronization2, timeline semaphores, dynamic rendering, maintenance4. Vulkan 1.4 или maintenance5 дают inline SPIR-V. Выбор устройства и поверхности определён в [device.rs](upstream/runtime/core/engine/vulkan/src/device.rs) и [wsi.rs](upstream/runtime/core/engine/vulkan/src/wsi.rs).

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

Кэш сохраняет mtime неизменных файлов и объекты Ninja, общий Cargo cache — `at1-vulkan-target/shared-v1`. SHA-256 повторно используется только для того же неизменяемого буфера; чтение с диска и восстановление изменённых файлов проверяют байты заново. [Одна native-компиляция и её provenance](docs/build/native-only-pipeline.md#сборка) действуют при попадании и пересчёте. Диагностика в `build-receipt.json`: `jobs`, `build_workspace`, `translation_cache`, `native_stage_cache_hits`, `timings`. Кэш удаляйте после остановки сборок.

- Время подготовки AOT отделяйте от компиляции PLAYER. При смене eerecomp сравните `input` и `output` в `at1-native-compilation.json`, а не хеш всего отчёта, связанного с генератором.
- При --jobs N > 1 Cargo получает N-1 заданий параллельно генерации C++, затем Ninja использует N. --jobs 1 последователен. `vulkan_seconds` — время сборки, `vulkan_wait_seconds` — только ожидание после AOT; параллельные интервалы не складываются.
- Изменение C++-потребителя стадии (например, `native/at1_widescreen.cpp` для screen) обновляет `module_sources`, но не обязательно её output. Изменение преобразования или входных единиц требует пересчёта; зависимости C++ проверяет Ninja.
- В PLAYER отложенные записи RAM реализованы в `memory.cpp`: правка `projected_ram.hpp` пересобирает этот объект; `memory.hpp` затрагивает его потребителей. Независимые fixtures подключают те же определения inline. Узкий `ps2/ee_clock.hpp` отделяет время камеры и анимации от зависимостей `ps2/system.hpp` и `ps2/scripted_input.hpp`.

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

В приватном Windows CI укажите полный SHA. [Параметры, кэш и артефакты](docs/build/windows-runtime-ci.md). Для Contributor SOURCE подготовьте собственный matching ELF и готовый Windows toolchain. Verifier повторяет native-компиляцию и C++ compile closure из извлечённого SOURCE.

```sh
python tools/verify_ru_source_build.py --source-archive "$SOURCE_ZIP" --elf "$ELF"
```

[Упаковка SOURCE/PLAYER](docs/build/portable-package.md) · [Проверки компонентов](docs/testing/portable-validation.md) · [Приёмка PLAYER](docs/testing/native-player-baseline.md)
