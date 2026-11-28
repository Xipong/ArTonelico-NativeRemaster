# Нативное владение графикой

Этот документ описывает действующий production-контракт. Общий обход моделей и полевых объектов, ранняя модельная проекция, запись примитивов, материалы, текстурные ресурсы и color/depth targets имеют нативных владельцев. Все обычные draw, включая offscreen, UI и ролики, поступают в `hwdraw`. Старый вычислительный raster engine `gs.wgsl` удалён. Оставшиеся исходные форматы и игровые callbacks обслуживают данные, состояние игры и продолжение исполнения.

История отдельных кандидатов и прежние списки частично перенесённых участков доступны в Git. Их ограничения не следует переносить на текущий код. При этом завершённое владение в исходниках и визуальная приёмка Windows PLAYER — разные утверждения; фактически выполненные проверки перечислены в конце документа.

## Владельцы и границы

| Этап | Владелец | Контракт |
|---|---|---|
| Списки моделей, сортировка, bounds и ранняя проекция | `native/at1_scene_lists.hpp` | Нативный обход до проекции, настоящие восемь углов bounds, исходные порядок, глубина и игровые побочные эффекты |
| Описатели и геометрия полевых объектов | `native/at1_scene_lists.hpp` | Все 55 видов описателя, обход decor/backdrop/floor, построение quad, полный floor clip/projector/packet author |
| Общая широкая видимость и координаты | `native/at1_scene_visibility.hpp`, `native/at1_widescreen.*` | Единая горизонтальная апертура; сохраняются W/Y/Z, специфические ограничения источника и точная принадлежность геометрии |
| Аутентифицированная установка владельцев | `tools/instrument_widescreen_units.py` | Полная замена тел исходных обходов вместе с продолжениями; проверка исходных хешей и композиции AOT |
| Очередь графических данных | `runtime/src/gs/gpu/gpu.cpp` | Единый `record_scene_input`, исходный порядок материалов, transfer, CLUT, draw, UI и scanout |
| Геометрия, материалы и исполнение draw | `runtime/src/gs/gpu/hwdraw.cpp`, `hwdraw.wgsl` | Обычная растеризация WGPU и нативная композиция на выбранных PC attachments |
| Импорт текстур | `runtime/src/gs/gpu/native_texture_cache.hpp`, `native_texture_overlay.hpp` | Raw source bits, прямое наложение актуальных native color/R32Uint planes, TEXA/CLUT и неизменяемый ресурс до fragment pass |
| Color/depth и обратная связь | `runtime/src/gs/gpu/hwdraw.cpp`, `native_memory_bridge.hpp` | Произвольные допустимые layouts, точный integer depth, ordered snapshots, импорт/экспорт на границах потребителей памяти |
| Переносы и преобразования исходной памяти | `runtime/src/gs/gpu/source_memory.wgsl` | Upload, local copy, CLUT, resolve, display и операции нативного canvas; исходного raster entry point нет |

Пути `runtime/` в таблице относятся к `upstream/runtime/runtime/`. Канонический `native/at1_scene_lists.hpp` зеркалируется в `upstream/runtime/runtime/include/at1_scene_lists.hpp`; сборка и экспорт SOURCE включают оба предусмотренных владельцем пути.

## Списки объектов до проекции

`at1_scene_lists` владеет следующими исходными участками. Верхние адреса интервалов исключены.

| Исходный участок | Нативная операция | Сохраняемое поведение |
|---|---|---|
| `0x14F4BC–0x14F7C4` | `project_model` | Обновление transform через игровой callback, объединение матриц, восемь углов, деление и исходное преобразование координат в integer, near/far и широкая видимость |
| `0x14FE1C–0x1500B8` | `render_models` | Проходы type 5 и type 0, состояние камеры, изменения материала, flush и переход к сортируемым моделям |
| `0x1500B8–0x1505E8` | `sort_models` | Проекция всего списка, запись visibility/depth, подготовка анимации, 4096 корзин и исходный порядок draw по типам |
| `0x1505E8–0x150680` | `collect_models` | Сбор ссылок из массива 608-байтовых объектов и передача нативному менеджеру |
| `0x157960–0x157D28` | `render_field_polygon` | Полный world transform, clip всех плоскостей, projection, material/CLUT callbacks, reservation и packet author для обычного и широкого пола |
| `0x15884C–0x158B58` | `clip_field_plane` | Обход рёбер, исходные epsilon и intersection arithmetic, одновременная интерполяция позиции/ST, возобновление после каждого законченного ребра |
| `0x159FB4–0x159FC4` | `init_field_record` | Инициализация вида полевого объекта и управляющих полей |
| `0x159FC4–0x15AAA8` | `author_fields` | Полная таблица 55 описателей, размеры, смещения, отражения UV, масштаб, полосы и tiled expansion, ограничения выхода и терминаторы |
| `0x15AAA8–0x15AAF8` | `field_list(decor)` | Последовательный обход 368-байтовых decor records с исходным callback |
| `0x15B640–0x15B690` | `field_list(backdrop)` | Тот же контракт для backdrop |
| `0x15B730–0x15B780` | `field_list(floor)` | Тот же контракт для floor |
| `0x15B7F8–0x15BB08` | `field_quad` | Нативное построение вершин, цветов и texture coordinates для STQ/fixed-UV records |

Ранняя модельная видимость больше не выбирается по whitelist статических ресурсов или отдельному type-3 admission. Один владелец проецирует статические, анимированные, skinned и billboard records; учитывает исходный запрет cull и индивидуальную дальнюю плоскость. Он сохраняет scratch bounds и поля объекта, которыми пользуются последующие callbacks. Sorted list содержит обычные исходные записи без приватных fringe tags и отложенной подмены visibility.

Прежние `at1_model_visibility.hpp` и `at1_model_visibility_sources.hpp` удалены вместе с runtime-зеркалами и зависимостями build, instrumentation, resource profile и SOURCE/PLAYER packaging. Остаточного production admission по этим helpers нет.

Состояние продолжения находится в исходных регистрах и guest frame. Allocation, transform, animation, resource lookup и per-object callbacks получают прежние аргументы и return PC. При yield нативный владелец возобновляется в том же месте, сохраняя ordinal, материал и уже выполненные побочные эффекты. Нативный код учитывает EE budget; ожидание callback не запускает обход повторно.

Инструментатор заменяет каждую исходную entry/continuation label безусловным вызовом соответствующего C++ owner и `return`. Обычного отказа, который передавал бы управление прежнему телу обхода, нет. Архив удалённого текста в base64-комментариях служит только для точного обратного восстановления и проверки композиции; он не компилируется и не может исполняться. Хеши исходного retail AOT и проверки границ остаются обязательными.

Пол также полностью принадлежит этим владельцам: `try_scene_side_clip`, `SceneClipStage`, копия CPU и ограниченный private replay удалены. Внутренние quad и 4:3 проходят тот же нативный clip/projector/writer, что широкий кадр. `scene_clip_aperture` выбирает исходные либо расширенные боковые плоскости; отсутствие широкого camera proof сохраняет исходные плоскости внутри того же C++ owner. Guest frames 928/176 байт удерживают состояние clip, материал и продолжения, а реальные EE cycles списываются по ходу исполнения. Yield не выбирает другой алгоритм и не повторяет уже выполненные рёбра или записи. Near plane, W/Y/Z, отдельные округления VU и EE и исходный порядок ST сохраняются.

## Видимость, геометрия и порядок

Qmap, actor, model и поддержанные source projector seams пользуются общим `at1_scene_visibility`. Решение принимается по настоящим координатам и source identity. Материал, наличие частной очереди или успешное выделение target не дают права сделать невидимый объект видимым. Сохраняются исходные игровые обновления, state-bearing records, W/Y/Z и ограничения packet writer.

Для 4:3 сохраняются исходные границы. Для широкого кадра world geometry получает горизонтальную проекцию на нативную цель; это не масштабирование уже готового изображения. Частичный scissor переводится в координаты цели, полный горизонтальный scissor позволяет рисовать допущенную широкую геометрию.

Point и line сохраняют дискретную семантику источника. Каждая исходная ячейка проверяется по исходному X/Y scissor до расширения в нативный quad и до Hor+ transform. Индекс шага линии, исходное число шагов, интерполяция цвета, UV/Q, fog и Z остаются прежними: пропуск отсечённой ячейки не сдвигает интерполяцию остальных.

Нативная запись сохраняет порядок исходных примитивов. Каждая draw получает свой effective setup, текстурный ресурс и требуемый snapshot назначения. Сходство blend/scissor само по себе не разрешает объединять разные текстуры. Восстановленный край использует тот же контракт ресурса и композиции, что соседний обычный draw.

Прежний tilebin scheduler удалён из PLAYER и его CMake source list. Очередь не строит списки raster tiles для исполнения старым вычислительным ядром. Количество примитивов в command metadata сохраняется для source provenance и диагностики; оно не задаёт работу отдельного raster dispatcher.

## Универсальный материал и текстурные ресурсы

`classify` выбирает нативную реализацию effective material. Простые эквивалентные случаи исполняются через обычные возможности WGPU; остальные допустимые состояния исполняет `native_compose` в `hwdraw.wgsl`. Сложное состояние blend, DATE, AFAIL, частичный FBMSK, PABE/FBA, scan mask, COLCLAMP, CT16 и точный Z не отправляют примитив в прежний raster engine.

Материальный путь сохраняет TFX/TCC, TEXA/AEM, fog, alpha/depth tests, порядок blend и запись каналов. DTHE/DIMX передаются в native setup: флаг DTHE занимает бит 16 (маска `65536`), DIMX — старшие 24 бита слов 8 и 9; младшие 8 бит остаются AREF и FIX. Это часть effective setup, а не отдельный постэффект всего кадра.

`TextureDecoder` сначала импортирует raw source bits, затем `native_texture_overlay.hpp` накладывает актуальные native color/R32Uint planes по принадлежащим им битам и ревизиям и только после этого применяет TEXA/CLUT. Это обслуживает также indexed, depth и format aliases без промежуточного экспорта native surfaces в packed memory. Fragment shader читает завершённый декодированный ресурс. Исходные mip descriptors, LOD, CLAMP, nearest/bilinear и replacement resources остаются свойствами конкретного материала.

Ключ cache включает параметры текстуры, палитру, TEXA/AEM, режимы и границы CLAMP, mip descriptors, sample density и ревизии native planes. Изменение памяти, CLUT, buffers или поколения источника отзывает соответствующий cache. Region clamp/repeat может расширить декодируемую область за номинальный TEX0 extent; размеры mip levels и footprint native overlay учитывают эту область. Результат импорта неизменяем до завершения использующих его draw, поэтому последующее обновление source memory не меняет уже записанную команду.

## Color/depth, feedback и потребители памяти

Нативные attachments являются источником актуального изображения. Цели выбираются по фактическому color/depth layout; привязки к двум заранее известным банкам или обязательному открывающему clear нет. Первый частичный writer импортирует необходимое исходное содержимое на своей границе очереди. Offscreen targets, framebuffer-as-texture и возвращение к ранее использованной цели обслуживает тот же renderer.

Цвет хранится в native color attachment; точный depth — в `R32Uint` с рабочим depth attachment для совместимых hardware operations. Общий физический depth layout может иметь одного владельца для нескольких color targets. Изменение цвета не очищает общий Z. Связка с authored scene operations сохраняет точные прежние integer samples там, где эти операции их не изменили.

Чтение изображения, которое было результатом более ранней draw, видит содержимое на определённой границе очереди. Самочтение и destination-dependent composition используют snapshot до соответствующего draw. Framebuffer source snapshots хранятся в самостоятельных native textures и создаются ordered texture copies. Прежние packed-memory snapshots и их compute dispatch удалены. Запись нового поколения не изменяет ранее записанные чтения.

`native_memory_bridge` обслуживает DMA/local transfers, palette acquisition, CPU readback/read_state и scanout в исходном ABI. Перед packed-потребителем или неизвестной командой он экспортирует грязные color/depth-плоскости в порядке записи **каждой плоскости**: младшая ревизия цвета не может перезаписать более свежий алиас из-за поздней записи сопряжённой Z. Для palette acquisition и IMAGE upload экспорт откладывается только при доказанном непересечении всех физических страниц dispatch с обеими грязными плоскостями. При пересечении экспорт остаётся полным, чтобы сохранить порядок алиасов. Последующая запись source memory импортируется в затронутые native attachments и отзывает texture cache. Texture decode читает native planes напрямую через overlay и не вызывает `export_dirty_surfaces`. Маски, CT24 high byte и соседние CT16 lanes сохраняются. Bridge не выполняет растеризацию, blend или depth test. Полная загрузка source state вызывает `scene_reset(true)`; обычный presentation reset сохраняет актуальное native содержимое.

`source_memory.wgsl` содержит преобразования и переносы памяти, загрузку палитры, resolve/display и native canvas operations. `kSceneDraw` и `kNativeUi` обозначают позиции нативных операций в общей очереди; для них не создаются и не запускаются старые compute raster pipelines. Старые `kSnapshot` и `kDecode` удалены; текстурные ресурсы импортирует самостоятельный `TextureDecoder`. `hwdraw` инициализируется также для offscreen/headless исполнения. FMV и UI подчиняются этому же порядку записи и жизненному циклу ресурсов.

Маскированный импорт после DMA освежает attachment для его нативных потребителей, но не делает его новой записью целой плоскости. Для декодирования затронутые биты читаются из packed memory; вне маски остаётся исходный порядок native planes. Иначе частичный импорт в старый CT24 возвращал старый RGB поверх более свежего CT32 даже в соседнем, не записанном DMA текселе. `test_native_source_memory_runtime.py` (`partial-alias-import`, 1×/2×) проверяет оба текселя и сохранение старшего байта.

## Что остаётся исходным ABI

Статически перекомпилированная игровая логика продолжает владеть игровыми событиями, transform/animation updates, загрузкой ресурсов, памятью исходных объектов и их callbacks. GIF, DMA, TEX/CLUT и сведения о форматах остаются интерфейсом уже существующих авторов данных. Эти интерфейсы позволяют сохранить порядок, игровое время и совместимость исходных ресурсов при нативном исполнении графики.

Наличие callback в EE dispatch или исходного формата в importer само по себе не обозначает неперенесённый renderer. Для определения владельца нужно пройти до фактического потребителя: кто обходит объекты, вычисляет admission, хранит ресурс и исполняет draw. Для заменённых list/projection spans ответом является C++ owner; для draw и composition — WGPU native scene renderer.

## Проверка и открытая граница

Для source author проверяйте exact retail ELF, AOT body and inverse
composition, source entry/resume, low budget и отказ; для GPU —
цвет, depth, blend, clip, порядок и живые readers.
[Компонентные и PLAYER проверки](../testing/native-player-baseline.md)
не заменяют полный игровой маршрут. Source adapters и packed readers
остаются, пока у них есть потребители; перенос части author не является
полным world-space renderer или допуском 240 Гц.


Точечные suites: `tests/test_native_render_ownership.py`,
`tests/test_scene_geometry.py`, `tests/test_scene_transport.py`,
`tests/test_native_model_shape_projection.py`, `tests/test_pc_scene_pabe.py`.
Source geometry transform/inverse: `tools/instrument_scene_geometry_units.py`.
