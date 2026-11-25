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
  --suite test_native_scene_cull.py \
  --output "$results"
```

Здесь `$results` тоже должен быть новым каталогом. CI сохраняет только
очищенный `summary.json`; временные DDS для проверки CLUT создаёт сам тест.
Диалоговая проверка компилирует настоящий C++-владелец с ASan/UBSan и
подставными границами RAM, шрифта и вывода. Эта выборка не требует `--aot`,
не выполняет шейдеры и не заменяет Windows PLAYER или сравнение с оригиналом.

Вторая задача CI, **native-boundaries**, отдельно проверяет AOT dispatch
без компиляции во время игры, передачу пакетов, установленные компоненты,
файловый ввод-вывод и поток состояния. Для неё нужен Clang. Ни ISO,
ни retail ELF для этой синтетической выборки не нужны. Полный запуск
транслятора и оригинальной кампании остаётся отдельной проверкой.

При переработке тестов оставляйте наблюдаемый результат: записанные байты VRAM,
событие ввода на нужном тике или отказ проверки испорченного архива. Не фиксируйте
разбиение загрузок на конкретные dispatch, старые списки файлов или текст старой
реализации, если они не часть контракта. Рендер-тест очереди допускает прямой
и обратный порядок независимых записей внутри dispatch, проверяя итоговые байты;
это не измерение GPU и не проверка WGSL.

## Когда нужен `--aot`

Runner по исходникам компилирует EE translator, проверяет `game-data/boot.elf` (или `--elf /путь/boot.elf`), извлекает `.init`/`.fini` через тот же `bootstrap_entries`, что и Windows builder, и передаёт их через `--entries`. Результат — `aot/generated-raw` и `aot/receipt.json` с хешами входов и выхода. Незасеянные units, другой ELF и ранее модифицированное дерево не эквивалентны этому входу. До начала зависимых тестов валидируются тела функций загрузчика, аллокатора и direct-entry ID. Ошибка генерации делает общий результат неуспешным; независимые CPU-проверки могут продолжиться.

- `test_game_source_bindings.py` и `test_instrumentation_composition.py` проверяют реальные исходные тела и порядок преобразований `NATIVE_TRANSFORMS`. Для автономных text fixtures передавай в `AT1_GENERATED` именно **raw**, не PLAYER-дерево с уже установленными перехватами: повторная инструментация может дважды сдвинуть один глиф.
- `test_native_slice_pipeline.py` проверяет обычный build driver, AOT, привязки адаптеров и отказы SOURCE/PLAYER при повреждении. Он моделирует Windows link, а не собирает рабочий EXE. Проверка исторического кэша требует исходного комплекта, а не его имитации.
- GCC годится для самого EE translator, но не заменяет Clang для VU или полного runtime. Не меняй CMake guard ради зелёного отчёта.

## Где заканчивается эта проверка

| Вопрос | Где проверять |
|---|---|
| PCM, фазировка стерео, очередь при загрузке сохранения, бинарный формат состояния | `test_audio_cpu.py`, `test_native_state_layout.py`: настоящий SPU2/SoundPipe, writer/reader, v11/v12 и повреждённые данные; устройство и планировщик в CPU-тестах изолированы. Для Windows audio предусмотрены `WINDOWS_CXX` и `WINDOWS_PYTHON`. |
| Очередь GPU, invalidation, device loss, успешный present | CPU-тесты компилируют реального владельца с подставными вызовами и заголовками `tests/vendor/wgpu-native/include`. Они не выполняют WGSL и не измеряют GPU. |
| Выполнение UI-шейдера | `tests/run_native_ui_linux.py --wgpu-library <sdk>/lib/libwgpu_native.so --backend vulkan --red-control`: реальные readback, шесть масштабов, отрицательные контроли alpha, sampling и origin. Нужен SDK с подходящими заголовками `include/webgpu`. |
| Игра, скорость, изображение, сохранения | [Обычный Windows PLAYER](../../SOURCE-BUILD.md), [изолированный прогон](native-player-baseline.md), [маршрут с русским пакетом](qa-ru-nemo-route.md). Для сравнения фиксируй данные, настройки и участок, для скорости — отдельно median/p95/p99 времени кадра, темп симуляции и показ. |
