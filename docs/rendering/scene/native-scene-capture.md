# Наблюдение сцены: от игрового объекта до команды GPU

`--scene-capture user-data/scene.json` сохраняет локальный отчёт, а не видео и не включает интерполяцию. Нужен **новый** `.json` внутри изолированного user-data с уже существующей родительской папкой, без reparse points. После выхода EE сохраняется последняя завершённая транзакция и счётчики отказов; не принимайте её за последнюю попытку. Отчёт может содержать игровые данные — не публикуйте его.

## Источник движения полевых актёров и Qmap

Штатные актёры отдают [позу до проекции](../hse/ordered-pose-handoff.md)
через `native/at1_scene_capture.hpp`. [Авторы Qmap](../widescreen/native-scene-side-clip.md)
отдают локальные mesh/material/camera records; привязка через геометрический
PACKED tag больше не нужна. `gpu.cpp::draw_world_geometry` получает постоянную
геометрию и отдельное состояние для shader projection. Видимость одного
quad, sprite или floor не доказывает состав всего кадра. Промежуточный draw
не публикует универсальную матрицу для mouse picking.

## Кто создаёт объект и что попадает в отчёт

- [`at1_scene_registry.hpp`](../../../native/at1_scene_registry.hpp): `0x1af104` (signed ID `+8`) и `0x1af14c` (signed вторичный ключ `+186`) каждый раз читают живую таблицу `0xd11e20`, возвращают первое совпадение в слотах 0..29 либо null. Не заводите host-кэш. Исходные владельцы: clear `0x1aed48`, slot 0 `0x1aee1c`, регистрация первого свободного 1..29 `0x1aee28`, выделение/конструктор `0x1aeedc → 0x1b3fdc → 0x1b4000`, удаление `0x1aee6c`. Потребители — позиционирование диалога `0x13e610`/`0x13f048`, скриптовый scale `0x1935a0`. Бюджет, watched memory, изменённый код или плохой указатель **до** совпадения ведут в исходный AOT; позже совпадения слоты не читаются.
- [`instrument_scene_units.py`](../../../tools/instrument_scene_units.py) проверяет целые ELF/AOT bodies. [`at1_scene_capture.hpp`](../../../native/at1_scene_capture.hpp) на границах `0x1b248c`/`0x1b24b0` копирует записи 30×432 байта и контекст 1184 байта. `0x1af380` рисует только 1..29; slot 0 в таблице — не его draw. `0x1afcf0`/`0x1b0fc0` остаются исходными. `0x1b2458 → 0x1af328` обновляет игру отдельно: не вызывайте его или draw повторно с таймера GPU.
- Преобразование в `0x1b5034`: временное `position +96` плюс `shake +400`, затем global origin `0x00a0ff98..0x00a0ffa7`. Контекст `0xd01850`: матрица `+80` даёт колонку `+384` матрицы `+336`, умножение через `+144` даёт `+208`; builder учитывает actor scale `+204/+208`. `origin_unchanged`, восстановление position и неизменный адрес сами по себе не доказывают семантику камеры или поколение актёра.

## Диагностические receipts исходных команд

Для оставшихся packet paths capture различает исходную запись, подтверждённую
передачу, сборку GIF/GS и завершение GPU. Эти наблюдения не являются путём
публикации постоянной геометрии. Claim привязан к source transaction, эпохе и
точному span; даже повторная запись тех же байтов отзывает его. CPU-команда
не означает исполнения на GPU. `queue_completion_proven` не означает
`present_proven`.

<a id="battle-hse-separate-ordered-dma-observation"></a>
### Отдельное наблюдение боевых HSE-пакетов

176-байтный claim боевого HSE не использует 112-байтную sprite claim. Для
`dma` недостаточно начального адреса банка: нужны точные байты, source
frame и ревизии. Совпадение на DMA ещё не подтверждает настоящий GIF tag и
GS kick. Для `PRE PRIM=0x154` ADC может подавить оба XYZ2 kicks, тогда
пустой `kicks` допустим. [Проверка GIF](../../../tests/rendering/effects/test_battle_hse_gif.py)
наблюдает этот контракт, а не результат показа.

<a id="opt-in-window-repeat"></a>
## Захват действительно поданной промежуточной позы

`--scene-capture` наблюдает исходные записи, а не включает интерполяцию. Для проверки production-motion запускайте [`tools/probe_portable.py`](../../../tools/probe_portable.py) на изолированной карте с `--interpolation-hz 240 --qa-motion-witness FIRST,LAST` (от 2 до 4096 кадров в пределах `--frames`), **без** `--frame-timing` или `--present-frame`. [`scene_motion_witness.hpp`](../../../upstream/runtime/runtime/src/gs/gpu/scene_motion_witness.hpp) сохраняет три RGB PPM до оконного HUD, без ресайза, и JSON: идентификаторы двух исходников, дробь позы и статус HUD. Комплект появляется только после успешного `SurfacePresent`. Это показ приложения, не наблюдение физического выхода. Средний кадр проверяйте отдельно от концов: движение, освобождённая область, окклюзия и отсутствие двоения. Кадры приватны; обычный пакет прогона их не включает.

Для связи с источником используйте узкое окно `AT1_MOTION_INGRESS_TRACE=FIRST:LAST`. Наблюдавшаяся публикация отдельных узлов не доказывает полный состав кадра. Если один из концов не удержан, материал или порядок не доказаны либо срок уже вышел, сохраняется исходный путь. [Тайминг и владелец показа](../presentation/presentation-timing.md#ordered-model-motion-admission).

```sh
AT1_GENERATED=/path/to/raw AT1_ELF=/path/to/boot.elf python -m pytest -q tests/rendering/geometry/test_native_scene_registry.py tests/test_scene_capture.py
python -m pytest -q tests/test_scene_provenance.py tests/test_scene_queue.py tests/test_scene_gpu_provenance.py
# Отдельно с закреплённым AT1_LINUX_WGPU_ROOT внутри agent-storage:
python -B tests/run_qmap_apron_wgpu.py --world-motion-only
```
