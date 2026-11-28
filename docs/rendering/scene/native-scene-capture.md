# Наблюдение сцены: от игрового объекта до команды GPU

`--scene-capture user-data/scene.json` сохраняет локальный отчёт, а не видео и не включает интерполяцию. Нужен **новый** `.json` внутри изолированного user-data с уже существующей родительской папкой, без reparse points. После выхода EE сохраняется последняя завершённая транзакция и счётчики отказов; не принимайте её за последнюю попытку. Отчёт может содержать игровые данные — не публикуйте его.

## Обычный источник движения полевых актёров

Штатная ветка `0x1b5034 → 0x127a88 → 0x127abc` помечает реально выписанные части актёра, однозначно найденного в живой таблице (включая slot 0, если его вывел прямой вызов). Ветки резервирования `0x127f08`, `0x12820c` и `0x1285c0` заканчивают запись на `0x128728`. Идентификатор `ACTR` задаётся слотом, порядковым номером части и номером треугольника в strip. Время жизни меняется при смене регистрации (включая повторную запись того же адреса), ресурса, cel, ориентации, проекционного масштаба, топологии и разрыве наблюдений. Очередь старых снимков теряет право на движение при сбросе.

Исходные XY/UV/Z, цвет, TEX0 и порядок загрузки CLUT не меняются. Метка занимает только игнорируемые биты в полностью переписываемых словах PACKED RGBAQ/UV — длина исходной передачи и границы банков сохраняются. Только полный действительный PATH3 tag может предложить `at1_geometry::Draw` на месте исходного kick: один sprite или два треугольника strip в порядке GS. Если renderer отказал, тег разделён между передачами или идентичность потеряна, исполняется обычный draw. Диагностический запуск `--scene-capture` оставляет исходные байты нетронутыми. Это не ветка HiP, не доказательство полного покрытия сцены и не подтверждение, что конкретный Лайнёр в Виоле использовал именно этот путь.

`tests/test_native_actor_visibility.py` проверяет исходный проектор и три AOT-ветки с приватными `AT1_ELF`/`AT1_GENERATED`; адреса материалов контролирует стенд. `tests/test_scene_queue.py` проверяет решение на реальном GIF/GS kick с тестовой границей renderer — отсутствие двойной растеризации, сохранение состояния при отказе и fallback на разрезанном пакете. Игра и вывод промежуточного снимка в эти проверки не входят.

## Исходные слои Qmap в Виоле

В ограниченной трассе Виолы (VBlank 8500–8531) наблюдались 8 767 штатных Qmap quad tags, 1 203 Qmap sprite tags и 64 projected actor sprite tags; авторы классического floor/fan и actor strip в этом отрезке не сработали. Из quad tags 5 571 были опознаны на EE, но только 640 получили прежнюю атрибуцию для защиты краёв атласа. Теперь `0x15c33c` привязывает quad к исходным list slot, descriptor, resource row и chart независимо от защиты краёв. Полный исходный PACKED tag проходит прежний PATH3; только совпавшие исходные `XYZF2` kicks получают часть и время жизни. `tests/test_qmap_atlas_transport.py` проверяет штатный writer, перенос через RAM и обе половины SPR, потерю атрибуции после записи и перемещение с устойчивой идентичностью. Трасса и тест не доказывают, что был показан промежуточный кадр.

## Кто создаёт объект и что попадает в отчёт

- [`at1_scene_registry.hpp`](../../../native/at1_scene_registry.hpp): `0x1af104` (signed ID `+8`) и `0x1af14c` (signed вторичный ключ `+186`) каждый раз читают живую таблицу `0xd11e20`, возвращают первое совпадение в слотах 0..29 либо null. Не заводите host-кэш. Исходные владельцы: clear `0x1aed48`, slot 0 `0x1aee1c`, регистрация первого свободного 1..29 `0x1aee28`, выделение/конструктор `0x1aeedc → 0x1b3fdc → 0x1b4000`, удаление `0x1aee6c`. Потребители — позиционирование диалога `0x13e610`/`0x13f048`, скриптовый scale `0x1935a0`. Бюджет, watched memory, изменённый код или плохой указатель **до** совпадения ведут в исходный AOT; позже совпадения слоты не читаются.
- [`instrument_scene_units.py`](../../../tools/instrument_scene_units.py) проверяет целые ELF/AOT bodies. [`at1_scene_capture.hpp`](../../../native/at1_scene_capture.hpp) на границах `0x1b248c`/`0x1b24b0` копирует записи 30×432 байта и контекст 1184 байта. `0x1af380` рисует только 1..29; slot 0 в таблице — не его draw. `0x1afcf0`/`0x1b0fc0` остаются исходными. `0x1b2458 → 0x1af328` обновляет игру отдельно: не вызывайте его или draw повторно с таймера GPU.
- Преобразование в `0x1b5034`: временное `position +96` плюс `shake +400`, затем global origin `0x00a0ff98..0x00a0ffa7`. Контекст `0xd01850`: матрица `+80` даёт колонку `+384` матрицы `+336`, умножение через `+144` даёт `+208`; builder учитывает actor scale `+204/+208`. `origin_unchanged`, восстановление position и неизменный адрес сами по себе не доказывают семантику камеры или поколение актёра.

## Как читать цепочку доказательств

1. **Производитель → scratch.** Семь qwords (112 байт), PACKED `60ab400000008001 / ffffffffff535316`; начало записи `0x127f08`, конец `0x128728`, `r20=actor+64`. Проектор сохраняет возврат `0x127ab0` по `sp+296`; возврат полевого caller `0x1b5294` лежит у обёртки по `sp+352` относительно того же `sp`. Обе записи проверяются при begin и finish; компонент, контекст, actor/slot и выровненный диапазон банка должны остаться теми же. Обрезанная/альтернативная ветка без begin ничего не доказывает. Фикстура выполняет исходные AOT записи обоих стековых кадров и сравнивает полный CPU/RAM/SPR для обоих банков × четырёх mirror branches × двух depth modes.
2. **Scratch → DMA → GS.** [`at1_scene_provenance.hpp`](../../../native/at1_scene_provenance.hpp) хранит две перекрывающиеся revision snapshots; запись даже тех же байтов в любой из семи qwords отзывает claim. `kGifScene` передаёт копию потока с непересекающимися claims; 64 на банк, 8192 байта на сообщение, 256 receipts. Serial одноразовый и не переиспользуется после reset. При конфликте первичны caption и другие существующие владельцы; маска, активный предшественник, неполный/чужой пакет оставляют исходные байты без атрибуции. `assembled_primitives` — сборка конкретного двухвершинного sprite, не полное покрытие сцены.
3. **GS → raster.** Смещение фиксируется в `draw()`, `flush_batch()` привязывает реальный batch, после tile jobs и `place_shapes()` проверяются финальные диапазоны и уникальные shape/source/parameter. `gpu_commands` владеет 28 primitive, 40 setup, 64 parameter words, не живыми указателями. Команда на CPU не означает исполнения на GPU. Изолированный verifier после drain принимает только успешный callback *именно этой* submission и epoch; ни callback, ни совпадение readback не доказывают present.

<a id="battle-hse-separate-ordered-dma-observation"></a>
## Боевые HSE: другая цепочка, другие пакеты

Наблюдатели `0x12820c`, `0x1285c0`, сброс writer `0x12fe90` не используют 112-байтовый sprite claim. `battle_hse` хранит последние 256 CPU-пакетов с учётом вытеснений. Поле `dma` остаётся `null`, пока штатная channel-2 передача из начала банка не подтвердит все 176 байт, source frame и ревизии; оно фиксирует EE sequence/address/QWC/offset. Байты идут через прежний PATH3, включая masking/held и оба queue drains. Пакет может попасть в IMAGE вместо PACKED: совпадения на DMA для идентификации примитива недостаточно.

`gif_cpu` требует настоящего GIF tag и совпавших GS kicks. `PRE PRIM=0x154` — **triangle strip**, ordinals XYZ2 3 и 4; ADC может подавить один или оба kick, тогда пустой `kicks` допустим. Атрибутированный `raster` — `kind=0`, финальные shape/setup/param и состояние собственной submission. Отброшенный, пропущенный или просроченный draw не завершён. `queue_completion_proven` не означает `present_proven`.

Точный вход `HSE_WITNESS_ZIP` для `tests/test_battle_hse_midpoint.py` и `tests/test_battle_hse_raster.py` (приватный, относительно `agent-work-main`):

```text
logs/agent-runs/at1-first-battle-dma-live-retry-385bb9caf20c4dd695ba6fb0b543ffd5/kept/out/hse-witness.zip
SHA-256 7d949d169e374f37e6c08b5ebf42c92ddac5b51aecdd4e6d79f5eabec9ca6472
```

Член `scene.json`, строки с `dma`: source frames `30189,30380,30381`, cels 10/11. Реальный захват доказывал передачу; повтор этих байтов при заданном состоянии GIF/GS — отдельная проверка. Для offscreen: `AT1_HSE_OFFSCREEN=1 HSE_WITNESS_ZIP=/path/to/hse-witness.zip python -m pytest -q -s tests/test_battle_hse_midpoint.py`. В тесте нет guest execution или окна.

<a id="opt-in-window-repeat"></a>
## Диагностический midpoint, не режим игры

`--qa-scene-replay VBLANK` требует `--scene-capture`, `--no-hd`, `2 <= VBLANK < --frames`; до 18 десятичных цифр. Отдельный запуск без snapshot/present-frame. `--qa-midpoint-output` (`PS2_GPU_MIDPOINT_OUTPUT`) допускает новый `.ppm` под user-data: P6, слева baseline, справа midpoint одного CT32/CT24 crop, не скриншот. Для пары нужны разные render VBlank, уникальный источник, неизменные origin/view/model/material, registry history, clipping и tile range, сдвиг не более 4 GS px по каждой оси. Только private submission патчит 28 слов; полный compute prefix раннего VBlank сохраняет последующие foreground draws. Устаревшие поколения, изменённые bindings, полностью закрытая/неизменившаяся выборка не дают сравнения.

`--qa-midpoint-present` (`PS2_GPU_MIDPOINT_PRESENT=1`) разрешает один незарегистрированный показ на уже запланированном deadline. Ранний оригинал должен получить ACK, непосредственно следующий — оставаться в памяти, но ещё не быть показан. Оба поля progressive с нулевым origin, без PC scene, sidecars, второго display circuit, overlay или screenshot. Сначала baseline replay должен побайтно совпасть со старым полем; каждая пара оригиналов/середины должна различаться только в объединении соответствующих sprite bounds, при неизменных live bindings. ACK нового оригинала остаётся до следующего обычного срока. Reset/resize, замена источника или поздний запрос — отказ. В русском режиме `--no-hd` не отключает локализованные bitmap overrides: высокий счётчик presents может означать лишь повтор прежнего изображения.

Полный отчёт по-прежнему указывает `interpolation_enabled=false`, `replay_enabled=false`, `fallback=original-raster`: без полного фона/порядка, slot0, камеры, жизненного цикла ресурсов/актёров и GS state нельзя обещать общую интерполяцию. Диагностическая пара не заменяет целевой QHD/UHD raster (2560×1440/3840×2160), проекцию мира или отдельные UI anchors.

```sh
AT1_GENERATED=/path/to/raw AT1_ELF=/path/to/boot.elf python -m pytest -q tests/test_native_scene_registry.py tests/test_scene_capture.py
python -m pytest -q tests/test_scene_provenance.py tests/test_scene_queue.py tests/test_scene_gpu_provenance.py tests/test_runtime_scene_motion.py
```

Исторические результаты с границами каждой фикстуры: [поиск](https://github.com/Xipong/ArTonelico-NativeRemaster/blob/981e2b3b28deb74fbc76b3248c32665a2d144fdf/docs/native-scene-registry.md), [capture/HSE](https://github.com/Xipong/ArTonelico-NativeRemaster/blob/981e2b3b28deb74fbc76b3248c32665a2d144fdf/docs/native-scene-capture.md), [DMA/GIF](https://github.com/Xipong/ArTonelico-NativeRemaster/blob/981e2b3b28deb74fbc76b3248c32665a2d144fdf/docs/native-scene-provenance.md), [GPU и отказы на Windows](https://github.com/Xipong/ArTonelico-NativeRemaster/blob/981e2b3b28deb74fbc76b3248c32665a2d144fdf/docs/native-scene-gpu-provenance.md).
