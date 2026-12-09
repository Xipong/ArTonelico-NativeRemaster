# Сборка Windows PLAYER

Профиль `at1-native-pc-v1` собирает `ArTonelico.exe` для Windows x64, SDL2
и Vulkan 1.3+. Понадобится японский retail ELF `SLPS-25604`. `eerecomp`,
`vurecomp` и `NATIVE_TRANSFORMS` из [драйвера](tools/build_windows.py)
готовят игровой код во время сборки. Полный запуск требует [импорта игровых данных](docs/content/resources/component-data-format.md).

Правьте адаптеры в `native/`, исходники runtime — в `upstream/runtime/`.
Выполните `python tools/native_sources.py --check` после изменения состава
файлов. Для UI layout используйте `python tools/ui_layout.py set <ID> <поле>=<значение>`
или `python tools/ui_layout.py generate` после правки `config/ui-layout.json`.
[Авторинг UI](docs/ui/ui-authoring.md) · [Нативный пайплайн](docs/build/native-only-pipeline.md).

## Рабочие каталоги

Из корня проекта создайте новый рабочий каталог вне checkout. `run` содержит
временные данные, `obj` — промежуточную сборку, `out` — результаты. Для
параллельных задач используйте отдельные каталоги. SDK и общий кэш держите
отдельно. `tests/run_portable.py --output` сам подготавливает эти пути.

```sh
set -e
AT1_WORK=/absolute/new-at1-work
mkdir "$AT1_WORK" "$AT1_WORK/run" "$AT1_WORK/obj" "$AT1_WORK/out"
export AGENT_RUN_DIR="$AT1_WORK/run"
export AGENT_OBJ_DIR="$AT1_WORK/obj"
export AGENT_OUT_DIR="$AT1_WORK/out"
```

## Windows из WSL

Установите Linux translator и Windows llvm-mingw, CMake, Ninja, SDL2 в
закреплённой SDK-схеме. Запустите builder в WSL с работающим Windows interop.
Если translator ещё отсутствует, выполните `python3 tools/build_local_translator.py`
и передайте напечатанный путь. Скрипту нужен Linux Ninja (`--ninja PATH`).
Из стабильного checkout можно указать `--runtime` другого дерева и сохранить
кэш `build/local-translator`. Бинарники публикуются по неизменяемым путям.

```sh
python3 tools/build_windows.py \
  --runtime /absolute/project/upstream/runtime \
  --translator /absolute/toolchain/eerecomp \
  --elf /absolute/game-data/boot.elf \
  --generated /absolute/new-generated \
  --destination /absolute/new-windows-build \
  --sdk-root /absolute/toolchains
```

Пути `--generated` и `--destination` предназначены для одного запуска.
Builder использует `--sdk-root` или `AT1_SDK_ROOT`. `cmd.exe` укажите через
`--cmd`/`AT1_WINDOWS_CMD`, если его нет в PATH. Публикация на Windows-том
требует `powershell.exe` или `AT1_WINDOWS_POWERSHELL`. Готовый каталог
публикуется одной операцией по новому пути.

## Сборка Vulkan renderer

Установите Rust 1.93+, libclang, `glslangValidator` и `spirv-val`.
Задайте `AT1_GLSLANG`/`AT1_SPIRV_VAL`, `VULKAN_SDK` или добавьте host tools
в PATH. Cargo проверяет и встраивает SPIR-V, fixture shaders собираются с
feature `shader-fixtures`. Windows target `x86_64-pc-windows-gnu` требует
host `llvm-dlltool`/`x86_64-w64-mingw32-dlltool` (`AT1_VK_DLLTOOL`). При
отдельном libclang задайте `LIBCLANG_PATH` и при необходимости
`BINDGEN_EXTRA_CLANG_ARGS`. Архив линкует llvm-mingw. CMake собирает его сам
или получает готовый архив от builder.

Минимум — Vulkan 1.3 с synchronization2, timeline semaphores, dynamic
rendering и maintenance4. При наличии Vulkan 1.4/maintenance5 позволяет
inline SPIR-V. Runtime выбирает формат/режим вывода и доступную WSI политику.
Точные условия проверяют [device.rs](upstream/runtime/engine/vulkan/src/device.rs)
и [wsi.rs](upstream/runtime/engine/vulkan/src/wsi.rs). Статический `at1_vulkan`
и Rust dependencies привязаны к текущим исходникам и
[Cargo.lock](upstream/runtime/engine/vulkan/Cargo.lock).

```sh
python tools/build_vulkan.py --sdk build/vulkan-sdk
export AT1_LINUX_VULKAN_ROOT="$PWD/build/vulkan-sdk"
python tests/rendering/source_memory/run_vulkan_compute_order.py --backend vulkan-cpu
```

Windows fixtures используют `AT1_WINDOWS_CXX` и `AT1_VULKAN_ROOT`.
[Пиксельный runner](tests/rendering/vulkan/run_vulkan_pipeline.py) принимает
путь к llvm-mingw и библиотеке. Полный C++ runtime требует Clang C++20.
Отдельную библиотеку можно собрать через
`cmake -S upstream/runtime/engine -B /absolute/new-engine-build -DCMAKE_BUILD_TYPE=Release`,
затем `cmake --build /absolute/new-engine-build --target at1_engine`.

## Повторная сборка

По умолчанию постоянный Ninja workspace находится в `SDK_ROOT/at1-build-cache`.
Выберите `--cache-dir` для другого постоянного места, например `/mnt/c/at1-build-cache`
для NTFS без WSL UNC. Используйте путь без пробелов и shell-метасимволов.
`--no-build-cache` переключает на свежий `AGENT_OBJ_DIR`. Не удаляйте кэш,
пока идут сборки. Без `--jobs N` параллелизм ограничивается CPU и RAM;
явный аргумент имеет приоритет над `CMAKE_BUILD_PARALLEL_LEVEL`.

Кэш сохраняет перевод ELF и проверенные native stages по точной идентичности
входов. Неизменные файлы оставляют mtime и объекты Ninja. Изменение ELF,
translator, настроек, stage inputs или toolchain вызывает нужную повторную
работу. Windows renderer синхронизирует исходники и делит Rust dependencies
через `at1-vulkan-target/shared-v1`. Для диагностики сохраняйте `build-receipt.json`
с `jobs`, `build_workspace`, `translation_cache`, `native_stage_cache_hits`
и `timings`. Для CI см. `build_cache.native_stage_hits` и этапы в summary.

## ThinLTO и PGO

Локальный builder и Windows CI принимают `--lto off` (default) или `--lto thin`
с отдельными workspace. CMake проверяет совместимые Clang и LLVM инструменты.
Флаги сохраняют `-ffp-contract=off` и исходную точность.

1. Соберите с `--pgo-generate /absolute/persistent/profiles`. Пройдите поле,
   меню, диалоги, бой, эффект и переход. Закройте игру штатно. Путь вывода
   на другом ПК задайте через `LLVM_PROFILE_FILE`.
2. Объедините `.profraw` версией `llvm-profdata` из того же LLVM,
   например `llvm-profdata.exe merge -o campaign.profdata C:/at1-profiles/`.
3. Соберите `--pgo-use /absolute/campaign.profdata --lto thin`. Проверяется
   SHA-256 профиля и согласованность его счётчиков. Сравните с базой на
   том же маршруте отдельно от сбора профиля. Храните профили вне поставки.

Прямой CMake принимает `AT1_LTO`, `AT1_PGO_GENERATE`, `AT1_PGO_USE`
и необязательный `AT1_PGO_SHA256`. Выберите один режим PGO на сборку.
[Clang PGO](https://clang.llvm.org/docs/UsersManual.html#profile-guided-optimization) ·
[ThinLTO](https://clang.llvm.org/docs/ThinLTO.html).

## Привязка исходников и кэш

Чистое Git-дерево получает scoped source inventory из checkout. Для
изменённого дерева создайте snapshot вне `upstream/runtime`.

```sh
python3 tools/source_tree_binding.py snapshot \
  --root upstream/runtime --output /absolute/new-runtime-binding.json
```

Builder принимает `--source-binding`, exporter — `--runtime-binding`.
`at1-source-tree-v1` связывает HEAD, prefix, SHA-256 каждого файла и scoped
diff. Новый snapshot нужен после изменения входов. Удаление либо перемещение
runtime-файла требует зафиксировать новую базу. [API и проверка](tools/source_tree_binding.py).

## CI и сборка из SOURCE

Для Windows CI укажите точный commit SHA в приватном workflow.
[Параметры, кэш и состав artifact](docs/build/windows-runtime-ci.md).
Contributor SOURCE требует собственный matching ELF. Verifier заново
выполняет `NATIVE_TRANSFORMS` и compile closure в подготовленном WSL окружении.

```sh
python tools/verify_ru_source_build.py --source-archive "$SOURCE_ZIP" --elf "$ELF"
```

[Упаковка SOURCE/PLAYER](docs/build/portable-package.md) ·
[Проверки компонентов](docs/testing/portable-validation.md) ·
[Приёмка PLAYER](docs/testing/native-player-baseline.md)
