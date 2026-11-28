# Проверка исходников без запуска игры

`tests/run_portable.py` проверяет CPU-код, форматы, привязку к исходной игре, кэш сборки и экспорт. Из корня checkout:

```sh
python3 tests/run_portable.py --list
python3 tests/run_portable.py --compiler clang++ --suite test_pointer_aspect_gate.py
python3 tests/run_portable.py --compiler clang++ --aot --output "$results"
```

`$results` — **новый** каталог; без `--output` runner создаст временный. `--suite` можно повторять. Нужны Python 3.12+, Git, CMake, Make, Clang с C++20 (`std::format` для использующих его тестов), `pytest Pillow numpy fonttools openpyxl`. В общем workspace используй существующий `scripts/agent-python` и `agent-storage run`; передай `--keep out/portable/summary.json`, а `--output "$AGENT_OUT_DIR/portable"` раскрывай **внутри** дочерней команды.

## Как читать результат

- `--list` показывает реальный выбор и драйвер. По умолчанию новый `test_*.py` запускает pytest. `test_pointer_aspect_gate.py` запускается отдельно через `STANDALONE`, поэтому одного `python -m pytest tests` недостаточно. `test_wide_list_packets.py` запускается через pytest с `--aot`; наличие `main()` не определяет драйвер. `test_embedded_player_startup.py` — отдельная проверка Windows с `--layout` или `--player`, а не тест Linux.
- У каждого модуля свои каталоги запуска, объектов, вывода и временных файлов. Runner очищает унаследованные `AGENT_*`, `AT1_*`, `PS2_*`, `PYTEST_*`, `PYTHONOPTIMIZE`; указывает `CXX` и runtime этого checkout. Чужие настройки pytest не должны скрывать падающие проверки.
- Сохраняй `summary.json` **и при ненулевом коде**. Он обновляется после AOT и каждого модуля. `started` — выборка не закончена. Ошибка, тайм-аут, пустая коллекция или отсутствующий JUnit — не пропуск. `skipped` означает, что собранные тесты явно отказались от запуска; причины приведены отдельно. Самостоятельный процесс не создаёт фиктивных pytest-кейсов.
- Для ошибки смотри `failure_reason`, `returncode`, `case_diagnostics` и `output_excerpt`; для тайм-аута — также `timeout_seconds`. `log` и `junit` отсчитываются от каталога результата. При передаче наружу проверь выдержки: полные JUnit, пути частных данных и сгенерированный retail-код не публикуются. Старый результат не пересчитывается после исправления: сохраняй результат нового прогона рядом.

## Быстрая проверка текстур и нативного текста

[`rendering-components.yml`](../../.github/workflows/rendering-components.yml)
запускает на pull request семь независимых от игровых данных модулей:
согласованность CPU-копий VRAM и очереди GPU, общий UI canvas, диалоговый
журнал и растеризацию, правки названий, перенос строк, UTF-8 и апертуру раннего отсечения 16:9. Для этой
выборки достаточно Python 3.12, `pytest` и GCC с C++20. Повторить локально:

```sh
python3 -B tests/run_portable.py --compiler g++ \
  --suite test_gpu_upload_batch.py --suite test_native_ui.py \
  --suite test_native_dialogue_ink.py --suite test_native_label_edits.py \
  --suite test_native_text_flow.py --suite test_native_utf8.py \
  --suite test_native_battle_numbers_renderer.py \
  --suite test_native_scene_cull.py \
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
raster kicks. Отдельный `test_effect_wave_family_wgpu.py` требует
`AT1_LINUX_WGPU_ROOT` и Vulkan: это полный offscreen color/depth readback,
а не часть CPU-only результата CI.
Сгенерированный код
и временные бинарники остаются в рабочем каталоге задачи; публикуется только
очищенный `summary.json`. Этот результат подтверждает соответствие перенесённого
участка и не означает прохождение игровой кампании.

При переработке тестов оставляйте наблюдаемый результат: записанные байты VRAM,
событие ввода на нужном тике или отказ проверки испорченного архива. Не фиксируйте
разбиение загрузок на конкретные dispatch, старые списки файлов или текст старой
реализации, если они не часть контракта. Рендер-тест очереди допускает прямой
и обратный порядок независимых записей внутри dispatch, проверяя итоговые байты;
это не измерение GPU и не проверка WGSL.

## Когда нужен `--aot`

Runner по исходникам компилирует EE translator, проверяет `game-data/boot.elf` (или `--elf /путь/boot.elf`), извлекает `.init`/`.fini` через тот же `bootstrap_entries`, что и Windows builder, и передаёт их через `--entries`. Результат — `aot/generated-raw` и `aot/receipt.json` с хешами входов и выхода. Незасеянные units, другой ELF и ранее модифицированное дерево не эквивалентны этому входу. До начала зависимых тестов валидируются тела функций загрузчика, аллокатора и direct-entry ID. Ошибка генерации делает общий результат неуспешным; независимые CPU-проверки могут продолжиться.

- [`test_game_source_bindings.py`](../../tests/test_game_source_bindings.py) и [`test_instrumentation_composition.py`](../../tests/test_instrumentation_composition.py) проверяют реальные исходные тела и порядок преобразований `NATIVE_TRANSFORMS`, включая совместное изменение камеры пола и glyph writer. [`test_field_camera_source.py`](../../tests/test_field_camera_source.py) и [`test_qmap_corner_source.py`](../../tests/test_qmap_corner_source.py) проверяют авторов до проекции. Для автономных fixtures передавай в `AT1_GENERATED` именно **raw**, не PLAYER-дерево с уже установленными перехватами: повторная инструментация может дважды сдвинуть один глиф.
- `test_native_slice_pipeline.py` проверяет обычный build driver, AOT, привязки адаптеров и отказы SOURCE/PLAYER при повреждении. Он моделирует Windows link, а не собирает рабочий EXE. Проверка исторического кэша требует исходного комплекта, а не его имитации.
- GCC годится для самого EE translator, но не заменяет Clang для VU или полного runtime. Не меняй CMake guard ради зелёного отчёта.

## Где заканчивается эта проверка

| Вопрос | Где проверять |
|---|---|
| PCM, фазировка стерео, очередь при загрузке сохранения, бинарный формат состояния | `test_audio_cpu.py`, `test_native_state_layout.py`: настоящий SPU2/SoundPipe, writer/reader, v11/v12 и повреждённые данные; устройство и планировщик в CPU-тестах изолированы. Для Windows audio предусмотрены `WINDOWS_CXX` и `WINDOWS_PYTHON`. |
| Очередь GPU, invalidation, device loss, успешный present | [`test_gpu_present_ack.py`](../../tests/test_gpu_present_ack.py) и [`run_gpu_presentation.py`](../../tests/run_gpu_presentation.py) компилируют реального владельца с подставными GPU-вызовами. [`run_native_motion_field_wgpu.py`](../../tests/run_native_motion_field_wgpu.py) проверяет цвет и обе плоскости глубины на Vulkan. [Чем эти проверки отличаются от игрового замера](../rendering/presentation/presentation-timing.md). |
| Выполнение UI-шейдера | `tests/run_native_ui_linux.py --wgpu-library <sdk>/lib/libwgpu_native.so --backend vulkan --red-control`: реальные readback, шесть масштабов, отрицательные контроли alpha, sampling и origin. Нужен SDK с подходящими заголовками `include/webgpu`. |
| Игра, скорость, изображение, сохранения | [Обычный Windows PLAYER](../../SOURCE-BUILD.md), [изолированный прогон](native-player-baseline.md), [маршрут с русским пакетом](qa-ru-nemo-route.md). Для сравнения фиксируй данные, настройки и участок, для скорости — отдельно median/p95/p99 времени кадра, темп симуляции и показ. |
