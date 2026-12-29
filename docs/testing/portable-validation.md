# Проверка исходников без запуска игры

Из корня checkout используйте Python 3.12+, Git, CMake, Make, Clang C++20, `pytest`, Pillow, NumPy, fonttools и openpyxl. Один запуск — новый `--output` либо временный каталог runner. Повторяйте `--suite` с путями от корня; короткое имя подходит только для уникального модуля. `--suite` принимает точный pytest node ID (`tests/путь.py::имя_теста`), в том числе конкретный параметр; запуск не расширяется до всего модуля.

```sh
python3 tests/run_portable.py --list
python3 tests/run_portable.py --compiler clang++ --suite tests/resources/test_asset_workspace_cli.py
python3 tests/run_portable.py --compiler clang++ --aot --output "$results"
```

Ищите тест у владельца в `tests/{ui,input,audio,resources,runtime,build_tools}`
или `tests/rendering/{geometry,materials,textures,resources,source_memory,presentation,effects}`.
Общие harnesses и межсистемные тесты лежат в `tests/`. Для прямого запуска
fixtures подготовьте [рабочие каталоги](../../SOURCE-BUILD.md#рабочие-каталоги).

## Выбор сценария

| Уровень | Входы и команда | Что он не подтверждает |
|---|---|---|
| Source-only | `python -B tests/run_no_game.py --group core` или конкретный CPU pytest | Retail AOT, реальный драйвер и окно |
| Retail AOT CPU | `tests/run_portable.py --aot --suite PATH`, или подготовленные входы ниже | Полную игру, SDL/WSI и аппаратную плавность |
| Offscreen Vulkan | SDK того же checkout, явный ICD, readback RGBA/depth | Реальный Present и целевой GPU, если адаптер программный |
| Windows compile / layout | [CI](../build/windows-runtime-ci.md) или `python tests/test_embedded_player_startup.py --layout PATH` | Игровую сессию: layout использует synthetic callback |
| PLAYER | [Сквозной retail](#сквозные-retail-сценарии), [маршрут](native-player-baseline.md) с изолированной установкой, картой и настройками | Весь сюжет и непроверенные устройства |

Выберите ближайший сценарий владельца; графический fixture не становится игровым E2E от того, что использует Vulkan.

| Задача | Запуск и входы |
|---|---|
| Форматы и импорт | `tests/resources/test_asset_workspace_cli.py`, `tests/test_artonelico_resources.py` |
| Редактор текстур | `python -m playwright install --only-shell chromium`, затем `AT1_TEXTURE_EDITOR_BROWSER=1 python -m pytest -q tests/ui/test_texture_label_editor.py` для HTML → правка → скачивание → загрузка |
| EE control, DMA и состояние | `tests/runtime/test_graphics_sync.py`; `tests/runtime/test_native_state_layout.py` проверяет [текущий формат checkpoint](../../upstream/runtime/runtime/include/ps2/state.hpp) и требует оригинальный `fonts.at1res` |
| Звук | `tests/audio/test_native_spu2_contracts.py`, `tests/audio/test_player_music_pack.py`, `tests/audio/test_audio_output_recovery.py`, `tests/audio/test_audio_cpu.py`. SDL через pkg-config/sdl2-config или `SDL2_INCLUDE_DIR`/`SDL2_LIBRARY`. Прямой pytest принимает `AT1_SDL_INCLUDE`/`AT1_SDL_LIBRARY`. Windows audio fixtures используют `WINDOWS_CXX`/`WINDOWS_PYTHON` |
| Нативный UI и текст | `tests/ui/test_native_ui.py`, `tests/ui/test_native_dialogue_ink.py`, `tests/ui/test_native_label_edits.py`, `tests/ui/test_native_text_flow.py`, `tests/ui/test_native_utf8.py` |
| Время и показ | `tests/rendering/presentation/test_visual_clock.py`, `tests/rendering/presentation/test_visual_timing.py`, `tests/rendering/presentation/test_native_display_control.py` |
| Offscreen Vulkan | Подготовьте SDK через `python tools/build_vulkan.py --sdk build/vulkan-sdk`, задайте `AT1_LINUX_VULKAN_ROOT` и выберите ICD. `tests/rendering/geometry/run_native_geometry_vulkan.py --work-dir "$results"` проверяет геометрию, RGBA/depth и переходы размеров |
| Движение сцены | `python -B tests/run_qmap_apron_vulkan.py --world-motion-only`, `--complete-motion-only` или `--particle-motion-only` с отдельными рабочими каталогами и SDK от того же checkout |
| Оконные шейдеры | `tests/run_window_ui_vulkan.py --work-dir <new-output> --backend vulkan`, `tests/run_hud_layout_vulkan.py --work-dir <new-output>`, `tests/run_native_hud_window_vulkan.py --work-dir <new-output>` |
| Запуск EXE | `python tests/test_embedded_player_startup.py --layout PATH` (synthetic callback), `--player PATH/ArTonelico.exe` (реальное окно). [Windows PLAYER](native-player-baseline.md) для игры, времени кадра и аппаратного показа |

## Как добавить сценарий

Если существующие проверки не защищают изменённое поведение, расширьте ближайший тест владельца вместо создания параллельного harness.
[NativeProgram](../../tests/native_fixture_build.py) задаёт единый список исходников,
флагов и зависимостей. Метод `fixture()` собирает один исполняемый файл на модуль.
Для разных вариантов ввода запускайте его в отдельных процессах с собственными
данными. Если меняется сам драйвер, общие объектные файлы можно подготовить один раз,
как в [сценариях выбора цели](../../tests/test_items_target_desktop.py).

Для изолированной функции EE подключите [ee_slice.hpp](../../tests/fixtures/ee_slice.hpp).
Он предоставляет RAM и scratchpad, а попытка обратиться к устройству или
передать управление планировщику прерывает тест. После проверки исходного ELF
загрузите сегмент через `ee_fixture::load_retail_payload`. Для проверок заголовка,
таблиц и идентичности файла нужен исходный образ целиком.

Если действие должно пройти через ядро, используйте [desktop_kernel](../../tests/conftest.py)
и [DESKTOP_PREAMBLE](../../tests/items_kernel_sources.py). В одном запуске pytest
тесты с одинаковыми флагами разделяют объектные файлы обработчиков. Каждый сценарий
получает отдельный процесс и собственную память. Для нового режима оптимизации
или санитайзеров собирайте соответствующий набор объектов отдельно.

При заданных `AT1_ELF` и `AT1_GENERATED` следующий набор проверяет отмену,
подтверждение и замену цели. В WSL выполняйте его через `scripts/agent-storage run`
из общей рабочей папки с `scripts/agent-python` в PATH.

```sh
agent-python -B -m pytest -p no:cacheprovider --basetemp="$AGENT_OBJ_DIR/pytest" \
  tests/test_items_list_cancel.py tests/test_shop_choice_desktop.py \
  tests/test_items_confirmation_desktop.py tests/test_items_target_desktop.py
```

| Симптом | Где наблюдать результат |
| --- | --- |
| Команда в бою меняется под мышью | [Ввод и селектор](../../tests/input/test_battle_desktop_pointer.py) разделяют наведение, поворот и подтверждение |
| Лайнер идёт медленно или меняет направление | [Кандидат шага](../../tests/native_field_pointer_cpu.cpp) и ответ коллизии задают движение до следующего тика |
| Пропадает часть эффекта | [Рецепт](../../tests/rendering/effects/effect_recipe_cpu.cpp) сохраняет порядок слоёв, [Vulkan](../../tests/rendering/effects/effect_renderer_vulkan.cpp) показывает результат наложения |
| При движении камеры дрожит линия или пропадает точка | [Сравнение пикселей QMap](../../tests/qmap_apron_vulkan.cpp) в режиме `--world-motion-only` у [runner](../../tests/run_qmap_apron_vulkan.py) сверяет фазы движения с независимой проекцией, включая дробные границы 16∶9 и 16∶10 |
| Зависает перебор моделей | [Коллекция](../../tests/rendering/geometry/native_model_collection_cpu.cpp) возобновляет обход на коротком бюджете без сброса позиции |

## Обязательный набор без игры

Это группы приёмки no-game и CI, а не предписание запускать полный набор при каждом изменении. Для локальной итерации выбирайте исполняемые проверки затронутого поведения; полный gate нужен в рамках соответствующей приёмки.

```sh
python3 -B tests/run_no_game.py --group core
python3 -B tests/run_no_game.py --compiler clang++ --junitxml /tmp/at1-no-game.xml
python3 -B tests/run_no_game.py --group vulkan --vulkan-sdk build/vulkan-sdk
```

64-битный Linux, Python 3.12+, pytest и C++20. Для полного набора нужны
также g++, Pillow, NumPy и ffmpeg. `core` покрывает транспорт, часы, ввод и
ошибки LZR. `runtime` (по умолчанию) добавляет файлы, SOURCE, IOP, звук,
диалоги и восстановление. `vulkan` проверяет снимки, пиксели, объём загрузок
и аллокации на работающем Vulkan (доступен Lavapipe). `--list` показывает
точные случаи. Skip, xfail, отсутствие выбранного теста или зависимости
завершают обязательный прогон ошибкой. CI убирает retail-входы до проверки.

Обязательный `runtime` запускает настоящий worker подготовки архивов и
выдачу через `at1_archive_io`: проверяет замену и отмену очереди, смену
установки, независимость обычного чтения и отсутствие фоновых записей в
RAM игры. Граница установленного диска задаётся fixture; worker и кэш
используются из production-кода.

## Итерация рендера без игры

Найдите владельца данных по [карте проекта](../PROJECT_MAP.md). Воспроизведите дефект
на минимальном входе и оставьте проверку наблюдаемого результата. Например, при
замене текстуры оставьте старого читателя, опубликуйте новую ревизию, отмените одну
отправку и сравните пиксели обоих читателей после повтора. Для изменения очереди
проверьте также заполнение, смену эпохи и освобождение последней ссылки.

Укажите в `AT1_LINUX_VULKAN_ROOT` SDK из проверяемых исходников. `AGENT_OBJ_DIR`
и `AGENT_OUT_DIR` должны указывать на временные каталоги одного запуска.
Для одной гипотезы передайте имена сценариев вместо `--all`.
Полный прогон CI через `workflow_dispatch` использует тот же `--all`. Он берёт
имена из скомпилированного реестра, добавляет сценарии
инициализации, ограничений устройства и границ отправки. Проверяйте строки
`SKIP` и возможности устройства отдельно. Отсутствие аппаратной функции
ограничивает вывод о соответствующем пути.

```sh
p=tests/rendering/presentation
AT1_VK_VALIDATION=1 python3 -B "$p/run_native_motion_prefix_vulkan.py" --optimize --all
```

Соберите `field` для каждой стороны с её исходниками и SDK. Используйте один
`native_pc_recording_bench.cpp` и одну версию наблюдателей, совместимую с обеими
сторонами. Проверьте `manifest.json`, включая компилятор, параметры и хеши
зависимостей. Если API изменился, обновите проверку владельца, сохранив
исходную нагрузку. Исторический адаптер живёт в соответствующем коммите.

```sh
p=tests/rendering/presentation
# Run in each source tree with side set to baseline or candidate.
python3 -B "$p/build_native_recording_bench.py" --workload field \
  --objects "$AGENT_OBJ_DIR/$side" --output "$AGENT_OUT_DIR/$side"

# Finish all builds before measuring. Use a fresh directory per comparison.
python3 -B "$p/compare_native_recording_bench.py" \
  --baseline "$AGENT_OUT_DIR/baseline/recording-bench" \
  --candidate "$AGENT_OUT_DIR/candidate/recording-bench" \
  --output "$AGENT_OUT_DIR/compare" --instances 1100 --pairs 10 --warmup 25 --samples 150
```

Для проверки частых смен материалов добавьте `--texture-run 1`. При измерении
видимости отдельно задайте `--visibility-batches N`. В каждом процессе две
исходные выборки и три промежуточные фазы до и после замера проходят через
пиксельный эталон. Сравнение отклоняет несовпадающие хеши RGBA и D32, адаптер,
параметры, порядок фаз и неполные серии. В `summary.json` смотрите следующие поля.

| Поле | Что проверить |
|---|---|
| `witness` | Адаптер, размер и контрольные суммы пяти состояний. |
| `runs[].counts` | Число объектов, проходы, команды, байты и удержания. Объясните изменение объёма работы. |
| `statistics` | Распределение всех выборок. `total_cpu` измеряет поток записи и отправки. `completed` включает ожидание очереди. |
| `paired_candidate_over_baseline` | Медиана отношений по парам и число пар с меньшим временем. Значение ниже единицы означает ускорение. |

Если есть заранее согласованный бюджет, `--max-cpu-p95-ratio R` возвращает
ошибку при превышении медианного отношения P95 времени CPU по парам и сохраняет
результат. Фиксируйте также P50, P99 и худший интервал. Для Lavapipe это
синтетическая стоимость в данном окружении. Для вывода о плавности нужен
отдельный замер на целевом оборудовании.

## Сквозные retail-сценарии

[Сквозные проверки мыши через код](mouse-player-e2e.md): SDL, штатная маршрутизация, оригинальные потребители, реальные Vulkan-пиксели и явные границы fixtures. Source-only settings не требуют retail-данных.

Задайте `AT1_RETAIL_PLAYER` (путь к EXE) и `AT1_INSTALLED_GAME_DATA` (каталог). Для обычного checkpoint нужен `AT1_QA_CARD`, для ролика и его восстановления — `AT1_RETAIL_MOVIE_STATE` (EE9600) и `AT1_RETAIL_MOVIE_CARD`, для диалога — `AT1_DIALOGUE_STATE` (EE15000) и `AT1_QA_CARD`. Запускайте pytest напрямую: portable runner намеренно очищает частные переменные. Используйте копии карты/состояния, не живой профиль игрока.

```sh
python -m pytest -q tests/rendering/presentation/test_retail_movie_playback.py \
  tests/runtime/test_player_checkpoint.py tests/input/test_player_dialogue_replay.py \
  tests/ui/test_native_text_bootstrap.py tests/audio/test_player_music_pack.py
```

### Из гостиницы в Карулу

Для [сравнения JP и RU](../../tests/rendering/presentation/test_karulu_player.py) задайте те же
`AT1_RETAIL_PLAYER` и `AT1_INSTALLED_GAME_DATA`. Укажите в `AT1_KARULU_CARD` путь
к карте, где после одного нажатия «вниз» в списке загрузки выбран слот гостиницы
«Под башней» (0:38). В `AT1_KARULU_RU` укажите каталог со собранными
`story.at1ru`, `ui.at1ui` и `menu.at1labels`. Тест копирует карту в отдельный
профиль для каждого запуска. Для программного Vulkan задайте `AT1_TEST_SOFTWARE_ADAPTER=1`.

```sh
python -m pytest -q tests/rendering/presentation/test_karulu_player.py
```

В 4:3 и 16:9 тест сравнивает четыре пары кадров при выходе из гостиницы и пять
пар на карте города. В гостинице должны совпасть все пиксели. В Карулу должны
различаться название и каждая из пяти строк, а за их пределами кадры должны
совпадать. Общий для обоих языков шов проверяйте отдельно
[по выборкам на стыках и регистрации масок](../../tests/rendering/textures/test_qmap_sheet.py).

## Когда нужен AOT

Runner принимает точный японский `boot.elf` (по умолчанию game-data/boot.elf; `--elf FILE` переопределяет), собирает translator и публикует raw-каталог с `at1-raw-ee-translation.json`. **Не подставляйте production generated**: он уже содержит native-вызовы. Один подготовленный raw-вход можно использовать в нескольких независимых проверках:

```sh
# AT1_WORK — новый каталог из SOURCE-BUILD.md; результаты не должны существовать.
export CXX=clang++  # или абсолютный путь к доступной версии Clang
python -B tests/run_portable.py --compiler "$CXX" --prepare-aot --output "$AT1_WORK/prepared"
python -B tests/run_portable.py --compiler "$CXX" --prepared-aot "$AT1_WORK/prepared/aot" \
  --suite tests/runtime/test_native_memory.py::test_native_memset_actual_aot_and_production_binding \
  --output "$AT1_WORK/memory"
```

`--prepared-aot` проверяет компилятор, dependency closure, ELF, entries, флаги,
квитанцию и все байты повторным исходным переводом. Не меняйте подготовленный
каталог; каждый suite или точный node ID получает отдельные временные каталоги.
Если необходим прямой pytest (например, нестандартный приватный fixture),
передайте **все** связанные входы:

```sh
AOT="$AT1_WORK/prepared/aot"
export AT1_ELF="$PWD/game-data/boot.elf"
export AT1_GENERATED="$AOT/generated-raw" AT1_TRANSLATOR="$AOT/eerecomp"
export AT1_ENTRIES="$AT1_GENERATED/bootstrap-entries.txt" AT1_AOT_RECEIPT="$AOT/receipt.json"
python -B -m pytest -q -rs tests/runtime/test_native_memory.py::test_native_memset_actual_aot_and_production_binding
```

При другом ELF передайте один путь в `--elf` и `AT1_ELF`. Для прямого pytest
выделяйте новые `AGENT_RUN_DIR`, `AGENT_OBJ_DIR`, `AGENT_OUT_DIR` на каждый запуск
(см. [рабочие каталоги](../../SOURCE-BUILD.md#рабочие-каталоги)); не делите
редактируемый text-stage между процессами. Проверяйте причину skip через `-rs`.
Компилятор translator может быть GCC, runtime/VU используют Clang.
Точный порядок и независимость raw/native-проходов описаны в [пайплайне](../build/native-only-pipeline.md#сборка).

[Общий fixture](../../tests/native_compilation_fixture.py) получает производственный
префикс через `compilation` или `compile_until`. При изолированной проверке эффектов
тест передаёт обработчику текущие файлы и исходный набор явно. Изолированный результат
не является продуктом для PLAYER. Отказы при повреждении raw-файлов проверяются
на входе общего компилятора. Проверки CPU продолжают исполнять выбранные реальные
retail-функции и сохраняют явные границы внешних вызовов.

Для ограниченных программ [`emit_fixture`](../../tests/aot_slices.py) принимает группы
полуоткрытых диапазонов адресов ELF. Декодер использует обычную семантику переходов,
слотов задержки и бюджета. Переход за пределы группы попадает в явный обработчик
с исходным PC и глубиной вызова. Нельзя обрывать диапазон между переходом и слотом
задержки. Проверку на синтетическом ELF можно запустить без файлов игры:
`python -m pytest tests/runtime/test_recompiler_indexed_jump_table.py -k bounded_code`.

- Проверить реальный ELF и композицию stages через [source bindings](../../tests/build_tools/test_game_source_bindings.py) и [instrumentation composition](../../tests/test_instrumentation_composition.py).
- Проверить Qmap/пол до проекции через [transport](../../tests/rendering/geometry/test_qmap_atlas_transport.py) и [camera source](../../tests/rendering/geometry/test_field_camera_source.py).
- Проверить [pipeline сборки](../../tests/test_native_slice_pipeline.py) на raw AOT, bindings и архивных отказах. Его Windows link моделируется.

## CI и результат

[Native runtime components](https://github.com/Xipong/ArTonelico-NativeRemaster/actions/workflows/rendering-components.yml)
запускает облегчённый набор на PR с кодом; Markdown проходит отдельный navigation gate. Расширенные CPU/AOT/GPU shards выполняются при ручном **Run workflow**. Push в main не повторяет полный набор. Обычный GPU smoke разделён на шесть независимых заданий с единым проверенным SDK; `native-gpu` требует успеха всех выбранных заданий. Native-boundaries smoke запускается параллельно с source-only acceptance, а прежний gate требует успеха обеих проверок. Синтетические проверки visual clock, SDL2 host pacing, asset workspace CLI и source/scene draw выполняются в source-only acceptance, а material/state с retail ELF остаётся в boundary smoke. Это исключает повтор одного и того же oracle в обычном PR, сохраняя различающиеся компиляторы и полный ручной runtime gate. Source-only acceptance распределяет модули между пятью изолированными runners (`--shard INDEX/COUNT`, по умолчанию `0/1`), не разделяя тесты одного модуля; JUnit сохраняется отдельно для каждого shard. Ordinary AOT smoke делит исходную выборку между шестью workers (два case shards для индексированного jump table), использующими одну проверенную source-bound translation в рамках того же run. Source-only и ordinary GPU компилируют синтетические C++ fixture units через опциональный ccache: preprocessed-content lookup, compiler content check, no direct mode, без sloppiness; link, dependency-receipt и AOT сборки не кэшируются. [Объём CI](../build/windows-runtime-ci.md#проверка-правок-ci). `--case-shard INDEX/COUNT` делит собранные pytest-кейсы,
каждая часть имеет отдельные временные каталоги. CI публикует очищенный
`summary.json`. Retail-данные, generated AOT и полные журналы остаются локально.

Linux GPU CI получает проверенный loader, Lavapipe, X11 и validation через
[ci_vulkan_runtime.py](../../tools/ci_vulkan_runtime.py). Реальный
`vulkaninfo --summary` подтверждает Vulkan 1.4 для устройства и loader.
SDK и Rust test executable сверяются по SHA-256; GPU smoke в полном наборе запускает
`--include-ignored` для API 1.3, maintenance5 и WSI с/без maintenance1.
X11 resource smoke выполняет 20 процессов через
`run_vulkan_compute_order.py --surface-x11 --resource-rounds 20` и останавливается
на первой ошибке. [Windows CI](../build/windows-runtime-ci.md) описывает
отдельную compile/package проверку.

Runner подготавливает рабочие каталоги отдельно для каждого модуля и
очищает унаследованные `AGENT_*`, `AT1_*`, `PS2_*`, `PYTEST_*`, `PYTHONOPTIMIZE`.
Сохраняйте `summary.json` на любом коде выхода. `started` означает
незавершённый модуль. Ошибка, тайм-аут, пустая коллекция и отсутствие JUnit
отличаются от явного skip. Для падения читайте `failure_reason`, `returncode`,
`case_diagnostics`, `output_excerpt`, затем `log` и `junit`. Повтор записывайте
рядом. Отдельно укажите пропущенные входы и пределы проверки.

## Что должен защищать тест

- Выполните штатный путь с заданным входом и проверьте наблюдаемый результат независимым эталоном: пиксели и глубину, PCM, доставленный ввод, сохранение, извлечённый архив или результат исходной функции.
- Если важен lifetime, проверьте старый кадр после нового, отказ устаревшего действия, отмену и отсутствие повторной доставки. Для AOT сравнивайте CPU/RAM и внешние вызовы после yield и resume.
- Сохраняйте точные значения на опубликованных границах. Для содержимого обновите внешние хеши повреждённого файла, чтобы reader проверил сам формат. Подтвердите результат экспорта из перемещённого дерева.
- Внутренние размеры, слоты, имена helpers и число проходов — диагностика, кроме случаев, где они сами являются контрактом (например, ограниченный бюджет или lifetime). Для новой регрессии подтвердите, что намеренно неверный результат ломает тест; используйте независимый эталон, а не тот же helper с обеих сторон. Требуйте непустое покрытие и проверяйте отказ правильной границы, а не случайную ошибку на входе. Измеряйте стоимость отдельным прогоном.

[Маршрут с русской локализацией](qa-ru-nemo-route.md) · [Релизная приёмка](../RELEASE_SCOPE.md).
