# Проверка исходников без запуска игры

`tests/run_portable.py` проверяет CPU-код, форматы, привязку к исходной игре, кэш сборки и экспорт. Из корня checkout:

```sh
python3 tests/run_portable.py --list
python3 tests/run_portable.py --compiler clang++ --suite tests/resources/test_asset_workspace_cli.py
python3 tests/run_portable.py --compiler clang++ --aot --output "$results"
```

`$results` — **новый** каталог; без `--output` runner создаст временный. `--suite` можно повторять. Используй путь модуля от корня репозитория; сокращённое имя файла допустимо, только если оно однозначно среди всех найденных suites. Нужны Python 3.12+, Git, CMake, Make, Clang с C++20 (`std::format` для использующих его тестов), `pytest Pillow numpy fonttools openpyxl`. Используй Python выбранного окружения. Внешние workspace-обёртки не требуются; runner создаёт изолированные каталоги сам. Для прямого запуска отдельных fixtures см. [рабочие каталоги](../../SOURCE-BUILD.md#рабочие-каталоги).

## Маршруты по области проверки

- `tests/rendering/{geometry,materials,textures,resources,source_memory,presentation,effects}/` — геометрия, материалы, текстуры, владение ресурсами, исходный транспорт, показ и эффекты.
- `tests/{ui,input,audio,resources,runtime,build_tools}/` — UI, ввод, звук, загрузка данных, исполнение и инструменты сборки.
- Общие harnesses, внешние runtime/retail entrypoints и межсистемные проверки могут оставаться в `tests/`. Исходники фикстур обычно лежат рядом с владельцем; `tests/fixtures/` и `tests/vendor/` не входят в discovery.

## Автономный обязательный набор без игры

Этот набор не запускает PLAYER и не использует оригинальный ELF, шрифтовой пакет,
AOT, установленную игру или пользовательские сохранения. Фикстуры выполняют
реальный код транспорта кадров, часов, ввода, декомпрессии, файлов, диалога,
аудио, отрисовки и восстановления состояния на синтетических входах.

```sh
python3 -B tests/run_no_game.py --group core
python3 -B tests/run_no_game.py --compiler clang++ --junitxml /tmp/at1-no-game.xml
python3 -B tests/run_no_game.py --group vulkan --vulkan-sdk build/vulkan-sdk
```

64-битный Linux, Python 3.12+, pytest и C++20; для полного набора также g++,
Pillow, numpy и ffmpeg. Группа `core` проверяет транспорт, часы, порядок ввода и отказ LZR.
Группа `runtime` (по умолчанию) добавляет остальные исходные интеграционные
проверки, включая чтение записи контроллера через игровой API и проверку
целостности поставляемого SOURCE-архива. Для IOP она проверяет доставку SPU/DMA при
запрещённых прерываниях, для звука — выдачу PCM при задержке чтения AFS, для RPK —
чтение независимой записи во время освобождения вытесненного ресурса. Группа `vulkan` требует настоящую библиотеку Vulkan движка и
работающий драйвер, включая программный Lavapipe; она проверяет снимки,
пиксели, объём загрузок и число аллокаций без требования конкретного handle.
Команда `--list` выводит явный набор. Любой skip, xfail, отсутствие выбранного
теста или зависимостей завершает обязательный прогон ненулевым кодом.
CI запускает исходный набор после удаления двух retail-файлов из временного
checkout; готовые PLAYER и AOT не подставляются. Это проверка подсистем, не
замена retail-прохождению, и не доказательство корректности всей игры.

## Сквозные сценарии

Для редактора текстур нужны Python, Pillow, pytest и Playwright с Chromium. Сценарий открывает поставляемый HTML, редактирует подпись, скачивает рецепт и загружает его снова. Ресурсы диска для этого прогона не требуются.

```sh
python -m playwright install --only-shell chromium
AT1_TEXTURE_EDITOR_BROWSER=1 python -m pytest -q tests/ui/test_texture_label_editor.py
python -m pytest -q tests/resources/test_asset_workspace_cli.py tests/test_artonelico_resources.py
```

Для проверки полной игры задайте `AT1_RETAIL_PLAYER` и `AT1_INSTALLED_GAME_DATA`. Ролик и восстановление используют `AT1_RETAIL_MOVIE_STATE` с кадра EE 9600 и соответствующую карту `AT1_RETAIL_MOVIE_CARD`. Диалогу нужны `AT1_DIALOGUE_STATE` с кадра EE 15000 и `AT1_QA_CARD`. Запускайте эти сценарии напрямую, чтобы передать им окружение установки.

```sh
python -m pytest -q tests/rendering/presentation/test_retail_movie_playback.py \
  tests/runtime/test_player_checkpoint.py tests/input/test_player_dialogue_replay.py \
  tests/ui/test_native_text_bootstrap.py tests/audio/test_player_music_pack.py
```

## Как читать результат

- Команда `--list` выводит пути выбранных модулей. Раннер собирает `test_*.py` через pytest. Для `test_wide_list_packets.py` требуется `--aot`. Для Windows PLAYER используйте отдельный сценарий `test_embedded_player_startup.py` с `--layout` или `--player`.
- У каждого модуля свои каталоги запуска, объектов, вывода и временных файлов. Внутри результата их путь совпадает с путём модуля (например, `tests/runtime/test_graphics_sync.py/`), включая одноимённые модули из разных каталогов. Runner очищает унаследованные `AGENT_*`, `AT1_*`, `PS2_*`, `PYTEST_*`, `PYTHONOPTIMIZE`; указывает `CXX` и runtime этого checkout. Чужие настройки pytest не должны скрывать падающие проверки.
- Сохраняй `summary.json` **и при ненулевом коде**. Он обновляется после AOT и каждого модуля. `started` — выборка не закончена. Ошибка, тайм-аут, пустая коллекция или отсутствующий JUnit — не пропуск. `skipped` означает, что собранные тесты явно отказались от запуска; причины приведены отдельно.
- Для ошибки смотри `failure_reason`, `returncode`, `case_diagnostics` и `output_excerpt`; для тайм-аута — также `timeout_seconds`. `log` и `junit` отсчитываются от каталога результата. При передаче наружу проверь выдержки: полные JUnit, пути частных данных и сгенерированный retail-код не публикуются. Старый результат не пересчитывается после исправления: сохраняй результат нового прогона рядом.

## Постоянная геометрия и контрольные состояния

Эта команда проверяет ресурсы, время жизни геометрии и сохранение EE control/IRQ после восстановления состояния.

```sh
python3 tests/run_portable.py --suite tests/runtime/test_graphics_sync.py
```

Реальный offscreen Vulkan/HW readback управляемых фигур и переходов aspect (без игры и swapchain):

```sh
python3 tests/rendering/geometry/run_native_geometry_vulkan.py --work-dir "$results"
```

Подготовьте SDK командой `python tools/build_vulkan.py --sdk build/vulkan-sdk` и задайте `AT1_LINUX_VULKAN_ROOT` на этот каталог. Нужны Vulkan-драйвер и Clang C++20; проверка использует ту же прямую Vulkan-библиотеку, что и PLAYER. Эта проверка не доказывает миграцию отдельных source authors, в частности Qmap: действующие проверки его writer/visibility — `tests/rendering/geometry/test_qmap_atlas_transport.py` и `tests/rendering/geometry/test_field_camera_source.py` (точные ELF / raw AOT).

## Аудио: SPU2, SoundPipe и устройство

`tests/audio/` содержит пары Python/C++ для SPU2 DMA/PCM/ADPCM/reverb и очереди, часов, смены режима и восстановления устройства:

```sh
python3 tests/run_portable.py --suite tests/audio/test_native_spu2_contracts.py \
  --suite tests/audio/test_player_music_pack.py \
  --suite tests/audio/test_audio_output_recovery.py
```

Проверки вывода звука через тестовое устройство SDL2 находят заголовки и библиотеку через `pkg-config` или `sdl2-config`. Для нестандартной установки задайте `SDL2_INCLUDE_DIR` и `SDL2_LIBRARY`. При прямом запуске pytest также доступны `AT1_SDL_INCLUDE` и `AT1_SDL_LIBRARY`. Синтетические CPU-проверки при этом остаются доступными. Там же находятся `tests/audio/test_audio_cpu.py` и проверки ADX; для retail-вариантов нужны указанные в тесте исходные данные.

## Непрерывное визуальное состояние и показ

```sh
python3 tests/run_portable.py --suite tests/rendering/presentation/test_visual_clock.py \
  --suite tests/rendering/presentation/test_visual_timing.py
```

Это production CPU-логика с контролируемыми границами GPU/растра. Для
сравнения RGBA и depth на реальном Vulkan запусти
`python -B tests/run_qmap_apron_vulkan.py --world-motion-only` с отдельными рабочими каталогами
и `AT1_LINUX_VULKAN_ROOT` (SDK с `include/at1/vulkan.h` и `lib/libat1_vulkan.so`).
`--complete-motion-only` проверяет полную упорядоченную композицию,
`--particle-motion-only` — источник частиц и выборку траектории на игровом времени. Эти тесты не запускают PLAYER.

## Быстрая проверка текстур и нативного текста

В Git checkout `.github/workflows/rendering-components.yml` запускает на pull request
независимые от игровых данных модули. В SOURCE workflow не поставляется; локально
доступны те же модули, в том числе:
неизменяемые изображения, палитры и порядок очереди, общий UI canvas, диалоговый
журнал и растеризацию, правки названий, перенос строк, UTF-8 и видимость исходных объектов. Для этой
выборки достаточно Python 3.12, `pytest` и GCC с C++20. Повторить локально:

```sh
python3 -B tests/run_portable.py --compiler g++ \
  --suite tests/ui/test_native_ui.py \
  --suite tests/ui/test_native_dialogue_ink.py --suite tests/ui/test_native_label_edits.py \
  --suite tests/ui/test_native_text_flow.py --suite tests/ui/test_native_utf8.py \
  --suite tests/rendering/presentation/test_native_display_control.py \
  --output "$results"
```

Здесь `$results` тоже должен быть новым каталогом. CI сохраняет только
очищенный `summary.json`; временные DDS для проверки CLUT создаёт сам тест.
Диалоговая проверка компилирует настоящий C++-владелец с ASan/UBSan и
подставными границами RAM, шрифта и вывода. Эта выборка не требует `--aot`,
не выполняет шейдеры и не заменяет Windows PLAYER или сравнение с оригиналом.

В том же workflow задача `native-boundaries` проверяет статическую диспетчеризацию,
установленные файлы, транспорт UI, формат состояния, нативные часы и прямой
обработчик настроек System. Проверка часов компилирует настоящий kernel serializer
и replay reader: старые picture-hold поля сохраняют свои смещения, а записи ввода
с удалённым альтернативным темпом получают явный отказ. Для этой синтетической
выборки нужен Clang; ISO и retail ELF не требуются.

Задача `native-aot` собирает переводчик из текущих исходников и запускает проверки
с `--aot`: привязки к ELF, композицию production-преобразований, LZR и уведомления
об изменении памяти, а также producer боевых чисел и жизненный цикл System.
LZR сравнивается с исходными
AOT-телами по регистрам, RAM, точкам приостановки и порядку наблюдаемых обращений
к памяти. Для чисел проверяются настоящий список, форматтер, пакеты, LRU,
состояние шрифта, отказ и продолжение после yield. Проверка списка декора
сверяет исходные пакеты и их порядок при расширенном раннем отсечении.
HSE-проверки извлекают все три таблицы режимов из ELF и сравнивают обе оси
общего wave author с настоящим AOT: параметры, геометрию, HSE/TIM-владение,
игровые записи, allocator, продолжение после yield и отсутствие заменённых
raster kicks. Отдельный `test_effect_wave_family_vulkan.py` требует
`AT1_LINUX_VULKAN_ROOT` и Vulkan: это полный offscreen color/depth readback,
а не часть CPU-only результата CI.
CI готовит raw AOT один раз на прогон. Независимые наборы используют
`--prepared-aot` из внутреннего кэша этого прогона и проверяют SHA-256 ELF,
компилятора, входов переводчика, всех сгенерированных файлов и привязок.
Тяжёлые композиционные проверки делятся через `--case-shard INDEX/COUNT`:
все собранные pytest-кейсы распределяются без пересечений, каждая задача
получает собственные изменяемые временные файлы. Сгенерированный код и временные
бинарники не публикуются как артефакты; публикуется очищенный `summary.json`
для каждой части. Этот результат подтверждает соответствие перенесённого
участка и не означает прохождение игровой кампании.

Для Linux GPU и save-проверок используется один Vulkan SDK, связанный с точными
исходниками crate, Cargo.lock, версией Rust и образом раннера. Архив,
библиотека и заголовки проверяются перед использованием; Vulkan-пакеты повторно
используются из кэша распакованных пакетов без повторной системной установки.
Подготовка Vulkan, GPU/save jobs и связанные producer/consumers AOT используют
Ubuntu 26.04 и Clang 22. Общая версия компилятора обязательна: AOT receipt
проверяет его SHA-256. CPU-наборы, которым этот SDK/AOT не нужен, используют
собственный runner из workflow.

[ci_vulkan_runtime.py](../../tools/ci_vulkan_runtime.py) получает loader,
Lavapipe, validation layers и X11 из официальных APT-пакетов, переносит пути
ICD/layers и выбирает библиотеки из проверяемого кэша. Перед GPU-тестами
настоящий `vulkaninfo --summary` должен показать API не ниже Vulkan 1.4
одновременно у loader и программного устройства. Версия в JSON manifest
сама по себе недостаточна; `MESA_VK_VERSION_OVERRIDE` запрещён. Отсутствующий
runtime или API 1.3 дают ошибку job: этот CI runtime нужен для проверки обоих
путей и не задаёт минимальные требования PLAYER. Поведение подготовки проверяет
[test_ci_vulkan_runtime.py](../../tests/build_tools/test_ci_vulkan_runtime.py).

Собранный из тех же исходников Rust test executable передаётся вместе с SDK
и проверяется по отдельному SHA-256. GPU smoke запускает все его тесты,
включая `--include-ignored`: выбор API 1.3, настоящие graphics/compute pipelines
без maintenance5 и acquire/present/discard/resize без maintenance1.
Отсутствующий runtime или validation layer не превращает эти проверки в PASS.

GPU smoke запускает resource/X11 fixture в 20 независимых процессах через
`run_vulkan_compute_order.py --surface-x11 --resource-rounds 20`. Это проверяет
повторяемость concurrent submit/completion и acquire/discard/present;
первая ошибка останавливает набор. Лог сохраняет последнюю пройденную границу,
а при native abort CI пытается получить ограниченный по времени GDB backtrace.
Диагностический запуск не меняет неуспешный результат исходного теста.

Автоматический прогон кодового PR выполняет пять задач. Они проверяют навигацию,
основные контракты C++, границы рантайма, трансляцию и выбранные проверки
retail AOT, а также порядок операций и пиксели HUD на программном Vulkan.
Прогон Markdown-изменений проверяет навигацию и документацию.

Чтобы запустить все наборы для ветки, выберите **Run workflow** в Actions →
**Native runtime components**. Ручной прогон включает все CPU- и AOT-шарды,
проверки импорта и сохранений, Qmap, интерполяции и эффектов на GPU.
В ручном прогоне итоговые checks `native-boundaries`, `native-aot` и
`native-gpu` требуют успеха всех своих частей.

## Что должен защищать тест

Сценарий задаёт вход и действие, исполняет штатный путь и проверяет наблюдаемый
результат: пиксели и глубину, PCM, записанные байты, доставленное нажатие,
содержимое сохранения или результат проверки архива. Ожидание задаётся
контрольными данными, независимым расчётом или исполнением исходной функции.
Копия проверяемой реализации и её собственные константы не служат независимым
эталоном.

- Не закрепляйте хеш Python AST, текст C++ вставки, размер частного класса,
  физический слот очереди, имя внутреннего файла или конкретное разбиение
  операций на dispatch, passes и submit. Рефакторинг с тем же результатом
  должен проходить проверку.
- Для времени жизни проверяйте доступность результата после освобождения
  входа, отказ устаревшего действия и отсутствие повторной доставки. Не
  открывайте частные поля через `#define private public`.
- Инструментированный AOT исполняйте: сравнивайте CPU/RAM и внешние действия,
  включая пустой ввод, отказ, yield и возобновление. Поиск имени hook в
  сгенерированном тексте не подтверждает его работу.
- Поставку проверяйте через экспорт, загрузку и потребление из перемещённого
  дерева. Набор заголовков и единиц компиляции выбирает текущая сборка.
- Сохраняйте точные значения там, где это внешний контракт: формат файла,
  опубликованный протокол, исходные инструкции и идентичность retail ELF.
  Проверки повреждений должны вызывать настоящий reader/validator. Для
  проверки смыслового содержимого архива обновляйте внешние хеши подменённого
  файла, чтобы отказ по CRC не скрывал отсутствующую проверку данных.
- При замене структурного теста сохраняйте сценарий регрессии в исполняемой
  проверке. Полезная отрицательная проверка: намеренная порча результата
  должна приводить к падению теста.

В Vulkan-проверках сравнивайте считанные с GPU цвет и глубину с независимым
эталоном. Для времени жизни проверяйте старый кадр после записи следующего,
а для отмены записи — какой кадр действительно выполнился. Число копий,
проходов, аллокаций и идентичность GPU-ресурсов не определяют корректность
изображения. Измеряйте накладные расходы отдельно. Для адресных проверок
Vulkan и телеметрии сохраняйте их собственные контракты: допустимые команды,
порядок выполнения и соответствие счётчиков фактической работе.

Рендер-тест очереди допускает прямой и обратный порядок независимых записей
внутри dispatch и проверяет итоговые байты. Это CPU-модель границы API;
выполнение WGSL и измерение GPU проверяются отдельно.

## Когда нужен `--aot`

Runner по исходникам компилирует EE translator, проверяет `game-data/boot.elf` (или `--elf /путь/boot.elf`), извлекает `.init`/`.fini` через тот же `bootstrap_entries`, что и Windows builder, и передаёт их через `--entries`. Результат — `aot/generated-raw` и `aot/receipt.json` с хешами входов и выхода. Незасеянные units, другой ELF и ранее модифицированное дерево не эквивалентны этому входу. До начала зависимых тестов валидируются тела функций загрузчика, аллокатора и direct-entry ID. Ошибка генерации делает общий результат неуспешным; независимые CPU-проверки могут продолжиться.

- [`test_game_source_bindings.py`](../../tests/build_tools/test_game_source_bindings.py) и [`test_instrumentation_composition.py`](../../tests/test_instrumentation_composition.py) проверяют реальные исходные тела и порядок преобразований `NATIVE_TRANSFORMS`, включая совместное изменение камеры пола и glyph writer. [`test_field_camera_source.py`](../../tests/rendering/geometry/test_field_camera_source.py) и [`test_qmap_atlas_transport.py`](../../tests/rendering/geometry/test_qmap_atlas_transport.py) проверяют авторов до проекции. Для автономных fixtures передавай в `AT1_GENERATED` именно **raw**, не PLAYER-дерево с уже установленными перехватами: повторная инструментация может дважды сдвинуть один глиф.
- `test_native_slice_pipeline.py` проверяет обычный build driver, AOT, привязки адаптеров и отказы SOURCE/PLAYER при повреждении. Он моделирует Windows link, а не собирает рабочий EXE. Проверка исторического кэша требует исходного комплекта, а не его имитации.
- GCC годится для самого EE translator, но не заменяет Clang для VU или полного runtime. Не меняй CMake guard ради зелёного отчёта.

## Где заканчивается эта проверка

| Вопрос | Где проверять |
|---|---|
| PCM, фазировка стерео, очередь при загрузке сохранения, бинарный формат состояния | `tests/audio/test_audio_cpu.py` и `tests/runtime/test_native_state_layout.py` проверяют SPU2/SoundPipe, чтение и запись v17, отказ старых снимков и повреждённых данных. CPU-тесты изолируют устройство и планировщик. Для Windows audio предусмотрены `WINDOWS_CXX` и `WINDOWS_PYTHON`. |
| Воспроизведение ролика и восстановление PLAYER | [Кадры ролика](../../tests/rendering/presentation/test_retail_movie_playback.py) и [повторный запуск из сохранения](../../tests/runtime/test_player_checkpoint.py) проверяют изображение на одних и тех же кадрах EE. |
| Выполнение оконного UI-шейдера | `tests/run_window_ui_vulkan.py --work-dir <owned-output> --backend vulkan` проверяет штатный SPIR-V оконного UI (`window_ui.vert`/`window_ui.frag`), C++ packet encoder и пиксели при разных размерах и DPI. `tests/run_hud_layout_vulkan.py` проверяет привязку HUD и обрезку. `tests/run_native_hud_window_vulkan.py --work-dir <owned-output>` выполняет связанный путь HUD через Window UI. Все три проверки используют SDK игрового Vulkan. |
| Игра, скорость, изображение, сохранения | [Обычный Windows PLAYER](../../SOURCE-BUILD.md), [изолированный прогон](native-player-baseline.md), [маршрут с русским пакетом](qa-ru-nemo-route.md). Для сравнения фиксируй данные, настройки и участок, для скорости — отдельно median/p95/p99 времени кадра, темп симуляции и показ. |
