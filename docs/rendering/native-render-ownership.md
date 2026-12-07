# Нативное владение графикой

Мировая сцена хранит исходную локальную геометрию и неизменяемые материалы в постоянных GPU-ресурсах. Камера, матрица экземпляра, состояние анимации и параметры эффекта отделены от геометрии. Каждый вывод вычисляет состояние на произвольном игровом времени и обращается к тем же ресурсам. Изменение камеры не создаёт GIF-пакеты, не запускает CPU-проекцию вершин и не загружает сетку повторно.

## Владельцы и границы

| Этап | Владелец | Контракт |
|---|---|---|
| Ресурсы мира | `native/at1_geometry.hpp::WorldResources` | Неизменяемые geometry/material/part leases; отслеживание реальных записей в исходную память, освобождения и смены мира |
| Типизированная сцена | `upstream/runtime/runtime/include/at1_scene_source.hpp` | `WorldGeometry`, `WorldMaterial`, `WorldModelState`, `WorldDraw`; никаких адресов VU-памяти, спроецированных пакетов или командного процессора |
| Исходные параметры экрана | `at1_screen_material_source.hpp`, `at1_screen_source.hpp` | Именованные fog/alpha/filter/clamp/scissor/depth/blend setters и готовые линии; owned значения идут в общей очереди рисования |
| Проецируемые исходные формы | `at1_projected_source.hpp` | Семь авторов линий, цветных полос и текстурных прямоугольников; source VU0 математика сохраняется, готовые вершины и explicit image/surface lease сразу передаются в Draw |
| Исходные экранные записи | `at1_screen_record_source.hpp` | Цветные и текстурные полосы, панели и список активных точек; resource/material callbacks и реальное продолжение point-loop сохраняются, выходной packet/cursor/capacity полностью удалены |
| Завершённые записи геометрии | `at1_geometry_record_source.hpp` | Результаты исходного projector/clipping передаются как triangle/fan с явными STQ, RGBA, XYZ и fog. ADC управляет только завершённым треугольником; material test, image/palette callbacks и их продолжения сохраняются |
| Анимированные исходные полосы | `at1_animated_strip_source.hpp` | Исходные animation/VU0/clipping и depth sort сохраняются. Три typed vertices принадлежат EE stack frame; группы 168/166, ADC и порядок провоцирующей вершины сохраняются через preemption и checkpoint. Сортируемые игровые записи читаются отдельным native draw author без packet generation |
| Qmap и окружение | `at1_qmap_atlas.hpp`, `at1_scene_lists.hpp` | Исходные локальные XYZ/UV, полы, decor, backdrop, panorama и billboard records |
| HiP | `upstream/runtime/runtime/include/at1_hip_scene.hpp`, `at1_scene_lists.hpp` | Подготовка Shape при загрузке, исходные части/секции/материалы, pose/light/blend state; обычная и cached ветки используют одну сцену |
| Камеры | `at1_field_camera.hpp`, `at1_scene_camera.hpp` | Исходные P/V и поза полевой и боевой камеры; отдельное сохранение игровых матриц picking |
| Очередь | `renderer.cpp`, `scene_stream.hpp`, `queue.hpp` | Очередь из 4096 ячеек упорядочивает команды и владеет описанием исходного изображения, экранными примитивами, границами ячейки атласа, параметрами подменного изображения и числами боя до обработки соответствующей ячейки. Геометрия с внешними ресурсами и холсты со своими массивами занимают билеты в ограниченных типизированных хранилищах. При исчерпании места производитель публикует накопленные сообщения и ждёт освобождения нужного ресурса |
| GPU-геометрия | `hwdraw.cpp`, `engine/vulkan/shaders/` | Постоянные локальные атрибуты и индексы, GPU-трансформация, проекция, source clipping, аппаратная D32-глубина и материалы |
| Материалы World | `native_pc_material.hpp` | Нативные blend, coverage и depth intentions; отдельные эффекты с реальной зависимостью от destination |
| HSE, спрайты и волны | `engine/scene_renderer.cpp`, `vulkan_scene.cpp`, `material_pipeline.cpp` | Общие постоянные quad/strip meshes, исходные параметры позы и эффекта, обновление только изменившихся uniform ranges |
| Визуальный вывод | `OwnedScene`, `VisualScene`, `VisualSceneOutput`, `VisualClock` | Постоянные экземпляры и ресурсы, события владельцев и один `record_at` для всего изображения; обычные GPU fences выходных целей |
| Текстуры | `at1_texture_construction_source.hpp`, `at1_texture_manager.hpp`, `at1_hip_textures.hpp`, `native_image_resources.hpp`, `native_image_binding.hpp`, `native_texture_cache.hpp` | Исходные image/mip/palette IDs, неизменяемые revisions, resident stock/HD images и leases записанных кадров. Шесть TIM-конструкторов и преобразование палитры FONT01 при cold start сохраняют исходные CPU allocation/conversion и channel/alpha math. Initial image и palette banks публикуются прямо; готовность, retire и повторное использование принадлежат нативному владельцу, без VRAM allocation, LRU, SDK envelope, TEXFLUSH и DMA |
| Основной дисплей | `at1_display_resources.hpp`, `at1_display_source.hpp` | Две цветовые Surface ID, общая Depth ID, исходный bank switch и типизированная очистка |
| Поверхности эффектов | `at1_surface_resources.hpp`, `at1_surface_source.hpp` | Неизменяемые color/depth leases, явные создание, выбор, очистка и освобождение; выборка по SurfaceId |
| Захват перехода | `at1_native_capture_source.hpp`, `native_surface_capture.inc` | Исходный выбор SurfaceId для каждого тайла, линейный RGB, immutable color lease и независимость от packed VRAM |
| Смена размера поверхностей | `native_surface_resample.hpp` | Перенос нативного цвета, глубины и состояния отложенного integer-экспорта с сохранением проекции |

## Исполнение Vulkan

C++-владельцы сцены задают материалы, зависимости и команды отрисовки.
Модуль [Vulkan](../../upstream/runtime/engine/vulkan/) владеет устройством,
очередью, swapchain и выделенной памятью. Он создаёт graphics pipelines
для dynamic rendering, загружает SPIR-V, подготовленный и проверенный при сборке, и записывает
команды через `ash`. Каждый binding указывает один тип ресурса и его доступ.
Флаги использования буферов, изображений и стадий шейдера передаются
в Vulkan напрямую.

Устройство выбирает физический GPU и очередь для поверхности при запуске.
Форматы, indirect draw, dynamic color, fragment interlock и WSI maintenance
зависят от возможностей выбранного устройства. Одно Vulkan-изображение
хранит один формат. Полное представление его mip-уровней и слоёв живёт
до удаления изображения. Материал и проход привязывают это же изображение.
Представления swapchain принадлежат его поколению.

Цветовые и глубинные цели используют один отсчёт на пиксель. Активный
проход принадлежит записывающему команды потоку и заканчивается вызовом
`at1VkRenderPassEnd`. Записанная работа удерживает ресурсы до достижения
их значения в timeline semaphore. При включённом `AT1_VK_QUEUE_TIMING=1`
очередь измеряет GPU-интервал каждой отправки. Завершение измерения после
исполнения команд публикует индексы отправок и длительности в наносекундах.

Политикой памяти владеют [`device.rs`](../../upstream/runtime/engine/vulkan/src/device.rs) и
[`resources.rs`](../../upstream/runtime/engine/vulkan/src/resources.rs) поверх `gpu-allocator`.
Linear buffers и optimal images используют раздельные пулы и native memory
requirements. Владелец буфера сразу выбирает одну из трёх политик:

| Память | Контракт владельца |
| --- | --- |
| `Device` | GPU-данные; обновление через явно записанную передачу или compute |
| `Upload` | Постоянный host pointer; запись нового неизменяемого диапазона и `BufferFlush` перед отправкой |
| `Readback` | Постоянный host pointer; ожидание конкретной producing submission, `BufferInvalidate`, чтение |

Некогерентные диапазоны согласуются с `nonCoherentAtomSize`. Свободный upload
page резервируется конкретным encoder, передаётся submission и освобождается
по её timeline либо при отмене незаписанного кадра. Резервирование возвращает
саму mapped allocation. Оно не создаёт вторую staging-копию. Данные и очистки
принадлежат автору: создание буфера или изображения не обнуляет содержимое.

Descriptor set содержит один неизменяемый список собственных ресурсов и
удерживает канонический layout. Владельцы программы задают layout явно;
reflection проверяет его при создании и сохраняет используемые bindings.
Запись draw посещает только изменившиеся входы. Изменение dynamic offset либо
значений материала не пересобирает зависимости. Lifetime каждой allocation
закрепляется в записанном encoder до завершения submission; временный список
зависимостей заимствует ресурсы без дополнительных reference-count операций.

[Контракт команд и WSI](presentation/presentation-timing.md#команды-vulkan-и-владение-swapchain)
разделяет GPU completion, владение presentation resources и физический показ.
Приватный [заголовок C++/Rust](../../upstream/runtime/engine/vulkan/include/at1/vulkan.h)
и [реализация](../../upstream/runtime/engine/vulkan/src/) собираются вместе.
PLAYER статически линкует рендерер. GPU-тесты могут загружать ту же реализацию
как динамическую библиотеку. [Cargo.lock](../../upstream/runtime/engine/vulkan/Cargo.lock)
закрепляет зависимости.

## Подготовка и передача исходного кадра

`WorldResources` строит адресный индекс при регистрации, изменении размера и освобождении исходного ресурса. Небольшая запись RAM проверяет кандидатов в затронутых 256-байтных ячейках; точное пересечение диапазонов определяет dirty update. Большая запись проходит каждый ресурс страницы один раз. Вложенные модельные части и разные представления одного диапазона сохраняют собственные зависимости.

Один исходный экземпляр HiP владеет неизменяемыми матрицами, освещением и blend-параметрами. Его меши разделяют lease до смены коэффициентов или UV-источника. Следующий экземпляр заново считывает RAM, даже если адреса прежние. Ни сравнение float, ни номер кадра не удостоверяют неизменность игровых данных.

Параметры камеры, позы и модели занимают новые неизменяемые slices `NativeParameterArena`. CPU записывает непосредственно mapped Upload-страницу и публикует новый диапазон перед передачей encoder на исполнение. Ранее записанные адреса не перезаписываются. GPU-результаты UV занимают Device-страницы; их владелец публикует результаты compute для известных shader readers перед raster scope. Отмена необязательной записи возвращает только её reservation, не изменяя состояние других command lists.

Дескрипторы материалов занимают неизменяемые диапазоны общих storage pages.
Точное равенство нормализованных параметров позволяет разделить один диапазон;
ограниченный индекс хранит слабую ссылку на страницу и смещение. Indirect
кандидат выбирает собственный дескриптор в vertex и fragment shader. Поэтому
разные fog, alpha reference и параметры выборки могут использовать одну
группу с общими pipeline, изображением и sampler. Прямой draw привязывает
свой диапазон. Текстурные, палитровые и decode-состояния сохраняют свои версии.

Локальные атрибуты, primitive metadata и индексы разных `WorldMesh` также
занимают общие неизменяемые GPU-страницы. Меш удерживает владельца страницы,
смещение локальных слов и начало vertex stream. Новые данные загружаются
соседним диапазоном перед передачей encoder; прежний диапазон сохраняется
после смены ресурса и rollover. Общий ограниченный кэш привязок объединяет
одинаковые GPU inputs разных владельцев материалов.

Нативный render pass продолжается через соседние независимые draw. Его закрывают реальные зависимости чтения/записи, смена attachments или граница ограниченного encoder. Обычные материалы мира пишут непосредственно в color + D32 attachments. Их записи не создают список промежуточных фрагментов, gather/resolve, color snapshots или вторую depth attachment. Порядок прозрачных слоёв и необходимые чтения поверхностей принадлежат общей очереди.

Нативный renderer находится в `upstream/runtime/runtime/src/render/`; `engine/` отсчитывается от `upstream/runtime/`. Адаптеры из `native/` подключаются напрямую в runtime и SOURCE, без копий в `runtime/include/`. [Точные маршруты по файлам](../PROJECT_MAP.md).

## Native jobs и граница EE

Готовый native encoder переходит от владельца записи к submit worker вместе
с конкретными texture/view поверхности и квитанцией картинки. Единственная
передача заканчивается после finish, submit, Present и release. Следующая
операция с общей очередью или swapchain получает CPU-владение обратно перед
использованием. Завершение этой передачи и завершение GPU submission — разные
события; время жизни GPU-ресурсов определяется их timeline receipt.

Source authors публикуют собственные `ScreenDraw`, `WorldDraw`, материалы,
изображения и запросы capture. Очередь удерживает значения или immutable leases;
у неё нет payload GIF, deferred scratch lanes, claim trailer или режима replay.
EE публикует draw, Present и управляющие сообщения в одну FIFO-очередь
владельца рендера. Перед ожиданием flush или checkpoint EE публикует
накопленные записи. Владелец рендера подтверждает барьер после обработки
предшествующих сообщений. Reset сохраняет своё место в очереди.

`graphics_sync` обслуживает только читаемые EE control bits. Он не знает
рендерер, ресурсы, вершины или память изображений. MSKPATH3 остаётся наблюдаемым
свойством EE и не блокирует native draws. VIF1 исполняет control/IRQ команды;
неожиданный DIRECT отвергается при чтении заголовка, до получения его данных.
DMA2 и graphics FIFO также отвергают raw graphics work. Сохранение состояния
содержит EE controls и фактический VIF cursor.

[`test_graphics_sync.py`](../../tests/runtime/test_graphics_sync.py) исполняет
реальные HW, DMA и VIF owners: отказ до чтения payload, MASK/MARK, IRQ stall и
acknowledgement, DMA hold, TTE chain, checkpoint, SPR↔RAM и уведомления native
resource owners о записях. Он не подключает renderer или packet interpreter.

### Исходные ресурсы и отложенный TIM2

Загрузочные хвосты Texture Manager передают типизированные images и
палитры непосредственно в нативную очередь. Qmap, actor, battle body и
материальные хвосты HSE сохраняют исходные resource/bank/row selectors.
У этих авторов удалена генерация BITBLT/TRX/GIF и SDK upload. Полный контракт:
[исходные изображения и палитры](scene/native-image-resources.md).

Preload TIM2 публикует полные линейные изображения и палитры из исходного
дескриптора. Его графические хвосты больше не вызывают TEXFLUSH, ожидание DMA
и SDK IMAGE. Реальные CPU allocation/load callbacks и их продолжения
сохраняют исходный порядок. Готовность descriptor, image/palette и выбранного
банка подтверждается успешной нативной публикацией. Retire, повторный
конструктор, замена RAM и сброс native image storage снимают её. Render thread
передаёт сброс через атомарную эпоху; сам кэш изменяет только EE-владелец.
Физические адреса, page LRU и поля прежнего размещения `+0/+4` в принятии
этого решения не участвуют. Typed setup/pixels, перехват Scope, их сообщения
очереди и render-обработчики удалены. Source-bound AOT проверяет байты
публикации, выбор банка, освобождение и поведение после yield.

Видео и фоны также публикуют исходные owned images. Общий IMAGE backend,
обратная графическая DMA, packed readback и их очереди удалены.

## Геометрия и время жизни

Создание ресурса проверяет и декодирует локальные вершины один раз. Обычная публикация проверяет только lease и параметры экземпляра. Статический ресурс не перечитывается целиком для каждого кадра. `WorldMeshCache` индексирует активные GPU-меши по идентичности неизменяемой геометрии: разные ключи ресурса разделяют меш, но освобождаются независимо. После освобождения последнего ключа удержанный записанным кадром меш остаётся живым только для этого кадра и не возвращается в индекс при новой публикации. Записи гостевой памяти сначала проходят дешёвую проверку затронутых страниц; только пересекающиеся ресурсы помечаются изменёнными. Повторная запись тех же байтов сохраняет прежний ресурс.

Реальное освобождение SDK-блока отзывает все пересекающиеся ресурсы. Перезапуск мира и загрузка сохранения меняют эпоху до изменения исходной RAM. Сохранение без загрузки, обычный yield и продолжение кадра не уничтожают постоянные сетки. Уже записанный GPU-кадр удерживает собственные ссылки до окончания использования, поэтому переиспользование исходного адреса не меняет старую выборку.

Пять исходных семейств Qmap публикуют world objects напрямую. Пол и окружение используют те же постоянные ресурсы. Адаптер Qmap передаёт границы ячейки атласа вместе с материалом конкретного объекта. Общая сетка сохраняется при смене дескриптора ячейки. Исходные callbacks материалов и продолжения остаются на прежних игровых границах. Размещения декораций и фонов удерживают версию экземпляра. Ревизии исходных диапазонов помечают изменённые tint, позу, геометрию, TEX0 и выбор CLUT. Новая камера не меняет версию экземпляра. Последовательные размещения с общей камерой передаются одним сообщением. Неизменившаяся группа использует прежний список экземпляров. Операция между размещениями или публикация очереди завершает группу на фактически посещённом префиксе. Упорядоченная публикация применяет запись текстурного состояния для следующих авторов. Пересекающий плоскости пол клиппируется один раз на сочетание геометрии, модели и плоскостей. Временная выборка удерживает готовые позицию и STQ в пределах жизни сетки; изменение плоскостей пересчитывает фактическое отсечение.

Type 50/51 в полевых комнатах декодируют signed material row при привязке
ресурса. Видимый проход применяет clamp и временный additive в прежней
позиции потока. После отрисовки, в том числе после её возобновления, закрытие
устанавливает авторский source-over. Скрытый упорядоченный слой сохранил
reset в repeat между этими действиями. Общие EE ветки обслуживают авторов
других объектов, а фазу TEST с `FB_ONLY` задаёт владелец материала экрана.
Границы смешивания, работа с атласом и тоном, выбор цвета и запись глубины
проверяются по отдельным данным их владельцев.

Динамические texture slots `2/3` у Qmap, пола и четырёх direct environment writers
выбирают конкретный нативный display bank, а slot `4` — уже опубликованную
capture surface. Эти пути обходят чтение старого descriptor, CLUT, residency
и upload callbacks. `WorldMaterial` удерживает
явный SurfaceId и сильную ссылку на нативного владельца. Политика размера и
формата берётся из этого владельца; отдельная запись `WorldDraw.tex0` её не
заменяет. Неизменные draw используют готовый материал своего контекста.
Display policy соответствует исходным `10D1EC → 10D288 → 109FAC/109F70`:
RGB8, `640×448`, TW=10, TH=9 и TCC=1. Выбор display bank не заменяет отдельно
выбранный capture owner. Сохранённое продолжение после игрового callback связывается с восстановленной
поверхностью новой эпохи, а уже отправленный draw сохраняет прежний lease.
Вызовы VRAM LRU `10D954` удалены и для обычных images; их реальные native image
и palette publications продолжают выполняться через исходных владельцев.

HiP подготавливает неизменяемые части при загрузке Shape. Первый draw или выборка UV для промежуточной позы записывает геометрию в резидентную страницу Vulkan. Планарные позиции, нормали, STQ и цвета сохраняются без экранной проекции. Холодная подготовка учитывает исходный порядок секций и границы разбиения, включая повторяемые вершины strip/fan. На кадре читаются hierarchy/model, camera, lights, коэффициенты материала и blend matrices; неизменные сетки не публикуются повторно.

Публикация изображений HiP вызывается прямо из владельцев списка моделей и
`hip_scene::submission`, сохраняя исходные границы чтения поздних payloads.
CPU-арена, реестр плагинов и исходные model constants инициализируются прежними
вызовами. Политика alpha/fog для Micro берётся из проверенного исходного boot
policy. Общая графическая арена SDK, mutable graphics contexts, packet/list
builders и их внутренние продолжения удалены. Финальный source stage проверяет
все generated calls и tail calls: обращение к снятому SDK останавливает сборку.
Последние общие FRAME/ZBUF/XYOFFSET и draw-environment builders также удалены:
полный ELF census подтверждает отсутствие constructed/data pointers и внешних
branches, а оставшиеся исходные callers уже принадлежат native owners или
снятым компонентам. Все их прежние entries и continuations отвергаются до
изменения CPU или памяти; CSR/Vblank callbacks и общий CPU DMA сохраняются.
Проверка [native SDK source lifecycle](../../tests/rendering/geometry/test_native_sdk_retirement.py)
сравнивает реальную CPU-инициализацию и 48 вариантов Micro с исходным AOT,
а затем исполняет каждый снятый entry и требует отказа без изменения CPU.

В Bank8 импорт связывает каждую фазу UV с её исходным автором и вычисляет значения, доступные следующей части. Действующая связь с вершиной сохраняет pose, camera и material её автора. Исходная поза даёт два 32-битных слова для каждой прочитанной позиции. Рендер использует эти слова напрямую и вычисляет UV в шейдере при изменении позы между игровыми кадрами. Диагностическое состояние хранит фазы AUV, граничные значения и сторону следующей входной группы. [Контракт моделей](scene/model-resource-lifetime.md).

## Назначение материалов и изображение

`native_pc_material.hpp` переводит исходные параметры в назначение материала:
opaque/cutout, source-over, reverse source-over, additive, subtractive,
scaled и difference. Pipeline key содержит аппаратные blend factors,
operation, depth comparison, coverage и channel write mask. Значения tint,
alpha reference и fixed opacity остаются параметрами материала; они не
создают отдельный shader или pipeline.

При создании World material renderer выделяет из исходного дескриптора
правила coverage, записи каналов, глубины и смешивания. Если эти правила
полностью определяют проходы, готовый план используется с любой позой.
Для остальных материалов выборка на заданном времени проверяет только
влияющие на план диапазоны opacity и RGB. Границы alpha вычисляются при
приёме неизменяемого меша и декодированного image/palette revision, включая
доступные mip levels. Неизвестная граница сохраняет исходную зависимость
от арифметики смешивания при alpha/128 выше единицы.

Модельное освещение сохраняет границы исходной opacity. Gloss использует
свой постоянный alpha, а material fade — границы исходного цвета и текущий
множитель. Подготовка меша собирает эти границы один раз; GPU продолжает
вычислять позу и освещение. Интерполяция использует фактические sampled
model parameters, включая промежуточный fade.

Цвет RGB и сохраняемая alpha имеют разные значения. Исходная opacity
`128` соответствует blend weight `1`, а записанный alpha byte остаётся
`128`. Dual-source blending передаёт их раздельно. Устройство без dual
source записывает alpha перед RGB с той же coverage и входной глубиной;
строгий GREATER не может отвергнуть alpha после собственной записи Z.
Предварительное умножение RGB на вес сохраняет усиленный tint до
attachment clamp.

Alpha test становится coverage. Если opaque core записывает глубину, а
translucent fringe сохраняет её, материал имеет два непересекающихся
coverage draw. Для ресурсов Qmap с фиксированными UV нативный renderer
вычисляет диапазон alpha из декодированных texels, доступных с учётом
CLAMP, repeat и соседей билинейной выборки. Когда весь диапазон удовлетворяет
одной стороне FB_ONLY, эта сторона выполняется одним проходом с исходной
точной фильтрацией. Изменяемые UV, неизвестные texels и цепи mip сохраняют
обычную обработку coverage. Для пересекающихся примитивов сохраняется исходный порядок
форм. Неизменные opaque и обычные translucent меши отправляются целиком.
Обычная выборка resident textures использует аппаратную фильтрацию;
palette expansion уже выполнен владельцем immutable image.

У палитрового атласа Qmap версия декодированных texels также хранит карту
ненулевой альфы. Из неё один раз для UV-чарта и режима адресации получается
область поддержки билинейной выборки. Мешающая ветвь `FB_ONLY` сохраняет
положительную альфу ниже порога. При нулевой альфе `source-over` сохраняет
RGB, а ветвь отказа сохраняет глубину. Поэтому материал RGB может передать
границу поддержки как более тесный scissor в affine viewport. Оба прохода
применяют его к исходным треугольникам с тем же порядком, UV и Z. Генерация
новой палитры или изображения пересчитывает область по собственным texels.
Формула viewport учитывает Hor+, масштаб и внешний запас по краю пикселя.
Пиксельный тест сравнивает эту границу с независимой билинейной выборкой.
[Проверка alpha support](../../tests/rendering/geometry/test_qmap_alpha_support.py)

Destination alpha, частичное сохранение битов каналов, signed extrapolation
и несовместимый raw-depth domain остаются явно названными зависимостями
эффекта. Только такие эффекты получают упорядоченный снимок необходимой
поверхности. Наличие эффекта не переключает обычные материалы на другой
renderer. Ошибка создания необходимого pipeline не выбирает запасной путь.

Контракт изображения сохраняет STQ/Q, coverage, окклюзию, порядок слоёв,
палитры и художественный вид. Он допускает соседний уровень RGB при
аппаратном blending и фильтрации; побитовая идентичность GS не является
общей целью. Отражённые панорамы и affine-камера Qmap сохраняют исходные
правила проекции. Нативная широкая апертура применяется к мировой сцене;
частичный scissor сохраняет исходный смысл.

Point и line рисуются на GPU через исходные логические ячейки. Проверка scissor выполняется до Hor+ расширения. Число шагов линии и интерполяция цвета, UV/Q, fog и Z не меняются при отсечении. Простой аппаратный line raster не подменяет этот контракт.

Материалы декодируются отдельно от геометрии. Секция без вершин применяет именованные параметры `WorldMaterial`. Дескриптор `SceneMaterial` связывает параметры растеризации и мипов с версией изображения или явно выбранной поверхностью. Для HD он удерживает GPU-буфер замены и параметры выборки. Каждый `WorldDraw` и `ScreenDraw` содержит собственные атрибуты вершин.
Глобального состояния цвета, UV, ST, fog вершины, PRMODE и сборщика примитивов нет.

Исходные SDK setters `10DF5C..10E9D0` передают именованные поля
`WorldMaterial` напрямую через `screen_source::submit_material`. Нативная
очередь сохраняет их место между world и screen draw. Отзыв растровой цели
при resize не отменяет материал той же исходной эпохи. Depth precision
берётся из display lease, а write mask — из аргумента игрового автора.
Адреса буферов и Z16S layout alias не выбирают нативную поверхность.

У этих авторов удалены создание тегов, output cursor/count, capacity flush
и запись AD. Игра продолжает обновлять свой material cache и возвращаться
через прежний ABI с исходным номинальным budget. Все вызовы старого
TEXFLUSH `10DE48` и его тело удалены: immutable native image revisions не
требуют отдельного graphics barrier. `10EE70` передаёт две исходные точки линии и цвет, сохраняя signed
coordinate packing и alpha blend. Неиспользуемые generic AD/reserve и
SDK writers удаляются только после проверки всех J/JAL и function pointers
полного закреплённого ELF; их промежуточные labels не исполняют старый путь.

Код авторов и неизменяемая blend-таблица проверяются при первой активации.
Запись в их диапазоны отзывает только соответствующее доказательство.
Проверка [`test_source_screen_material.py`](../../tests/rendering/materials/test_source_screen_material.py)
исполняет исходный AOT и нативный результат: оба контекста, blend choices,
depth formats, clipping, линии, ABI/cache, очередь значений и запрет записей
в прежний packet object/payload.

Обычное изображение хранится в sampled RGBA8, включая развёрнутую палитру. Готовые DDS BC1/2/3 используют сжатые GPU-форматы на поддерживаемом устройстве. Аппаратная выборка применяется там, где допустимо её округление. Временная выборка использует image/palette leases соответствующего события владельца. Повторные байты
сохраняют ресурс, изменённый источник создаёт revision. Чтение поверхности
выбирается по SurfaceId и отделяется от следующей записи через COW.

## Динамика на игровом времени

Камера, трансформации, скелетные анимации и эффекты принадлежат своим
нативным авторам. `at1_visual_state.hpp` хранит неизменяемые кривые владельцев;
`at1_hip_game_pose.hpp` вычисляет исходные tracks на дробном времени и собирает
иерархию. EE сохраняет исходные целые обновления. Рендерер не читает изменяемую
RAM и не обновляет игровые курсоры.

`OwnedScene::record_at` выбирает единое абсолютное время для всех объектов.
Постоянный реестр экземпляров удерживает geometry/material/image leases и
порядок слоёв. Числовые каналы, события ресурса и интервалы видимости
принадлежат конкретным владельцам. До смены cel/атласа/клипа используется
предшествующее состояние; в точке события — новое. Ни две законченные сцены,
ни отдельные исходные и промежуточные проходы не нужны.

Готовый план материала и постоянный меш переиспользуются. Меняющиеся
числовые параметры записываются в новые slices; их GPU lifetime определяется
индексом отправки. Отложенная публикация CPU-состояния не создаёт пустую
GPU-отправку. Растровое представление поверхности создаётся тем же
`record_at`, когда оно нужно конкретному потребителю feedback/capture/readback.

World и authored effects используют аппаратную D32-глубину. Integer depth
остаётся отложенным экспортом для реального raw depth потребителя или
checkpoint. В подтверждённом 24-битном домене сохранённая зависимость
поверхности удерживает color + D32 без лишней копии integer depth.
Высокие биты исходного Z32 сохраняются там, где имеют самостоятельный
смысл; см. [контракт ресурсов](scene/native-resource-lifetimes.md).

UI, видео и операции поверхностей сохраняют исходный порядок.
[Игровое время и единый показ](presentation/presentation-timing.md)
отделены от подготовки неизменяемой геометрии.

## Color/depth, feedback и capture

Графические draw используют именованные нативные attachments. ColorId и
DepthId определяют владельца; source register bits задают только материал.
Самочтение удерживает цвет после предшествующей записи. Depth owner экспортирует
integer Z из актуальной глубины по запросу потребителя. Capture получает RGB напрямую из
поверхности. Ни одна граница не импортирует или экспортирует память GS.
[Контракт ресурсов](scene/native-resource-lifetimes.md) описывает lifetime,
resize и RGB-only update. Состояние сохраняет display и offscreen owners,
числовые идентификаторы, форматы, размеры, RGBA, integer depth и float depth.
При загрузке owners создаются в новой эпохе, а выбор текстуры восстанавливается
через их SurfaceId. Старые leases не получают права на новую поверхность.

Выборка нативного изображения и поверхности не использует physical base,
buffer stride или совпадение адресов. Эти поля исключены из source material;
GPU получает размер, формат и immutable owner. Старые распознаватели полос
волны и feedback apron, которым требовались адресные поля, удалены вместе
с их дополнительной геометрией и shader branch. Исходная геометрия Qmap,
нативные волны и явные операции чтения поверхностей остаются у своих владельцев.

Продолжение эффекта сохраняет исходные PC/SP/RA, владельца и фазу callback.
Загрузка во время работы другого гостевого потока не запускает callback
повторно: соответствие проверяется, когда сохранённый поток действительно
возобновляется. Предыдущие форматы состояния отвергаются до изменения RAM.

## Что остаётся исходным ABI

Игровой AOT продолжает обновлять объекты, анимации, сортировку, видимость, память и callbacks. Матрицы и bounds, которые читает игровая логика, сохраняются. Порядок моделей хранится компактно по глубине и исходной позиции. Контрольное состояние сохраняет незавершённые проходы сортировки, включая текущую позицию и фазу. Serialized continuation state не повторяет уже выполненный callback после yield или восстановления состояния.

Исходные format, alpha, depth и sampling значения переводятся в нативные
материалы у конкретных авторов. EE CSR/IMR, field и Vblank остаются игровой
синхронизацией в `graphics_sync`. Эмуляция FINISH/SIGNAL, BUSDIR, графические
регистровые вершины, VRAM и CLUT-память удалены. Графический payload не проходит VU/VIF/DMA/GIF assembler;
единственный raster pass выполняет Vulkan. `engine/vulkan/shaders/canvas*.comp` обслуживает
canvas; transfer/CLUT/resolve shader и raw command execution удалены.

Обычные SDK DMA helpers остаются для реальных CPU-операций. В частности,
`365A68`, `365B40`, `365BC8` и `365C10` сохраняют и возвращают Scratchpad через
каналы 8/9 в файловом middleware. Это перенос байтов CPU; он не создаёт
изображение и не передаёт графические команды. Проверка
[`test_graphics_sync.py`](../../tests/runtime/test_graphics_sync.py) исполняет
эти каналы через production DMAC и отдельно требует отказа на снятых
графических входах.

## Проверка

- [`test_native_pc_material.py`](../../tests/rendering/materials/test_native_pc_material.py) проверяет независимую blend/coverage/depth арифметику. `run_native_motion_prefix_vulkan.py native-pc-materials` отправляет source-owned WorldDraw через штатный renderer и сравнивает RGBA/D32 с независимым эталоном, включая усиленный tint, core/fringe, порядок слоёв, depth ties и промежуточную камеру. `native-depth-owner` проверяет отложенный экспорт и переиспользование raw scratch.
- [Qmap и пол](widescreen/native-scene-side-clip.md), [HiP](scene/model-resource-lifetime.md) и [HSE/частицы](hse/ordered-pose-handoff.md): исходные авторы, продолжения, dirty/free/reuse и сравнение RGBA/depth с независимой арифметикой.
- [`test_scene_capture.py`](../../tests/test_scene_capture.py) и [`test_native_resource_runtime.py`](../../tests/rendering/resources/test_native_resource_runtime.py): порядок доставки, итоговые байты и время жизни загрузок. [`test_engine_scene_material_vulkan.py`](../../tests/rendering/materials/test_engine_scene_material_vulkan.py) проверяет цвет и глубину через реальный readback. Для PABE тот же набор Vulkan-ресурсов сравнивает итоговые пиксели с исходной формулой ([пиксельные примеры](../../tests/rendering/materials/native_pabe_pixels.inc)).
- `--scene-audit`: `native` обозначает выбор готовой нативной цели. Метки аудита не считают draw, completion или аппаратный scanout.

В [игровом прогоне](../testing/native-player-baseline.md) отдельно измеряются EE 60 Гц, CPU/GPU frame time и показы при произвольной частоте, включая 70/117/170 Гц. Физическая развёртка и FreeSync проверяются на активном дисплее.

## Исходные проецируемые формы

`instrument_projected_units.py` заменяет семь оставшихся авторов
`155634`, `155B64`, `155C58`, `156B64`, `1571B4`, `157FC8`, `15811C`.
Вызовы исходного проектора `15873C`, отсечение, преобразование целых
координат эффекта и реальные image/palette callbacks сохраняют порядок и
продолжения после приостановки. Native `Draw` получает завершённые позиции,
цвет, UV либо STQ, выбор контекста и художественные параметры материала.
Временные packet templates, ёмкость, flush и запись output cursor отсутствуют.

Авторы с дескриптором передают принадлежащие ему image/palette identities.
Поверхностные прямоугольники и полосы используют выбранный исходным эффектом
`SurfaceId` с сильным lease. Значение texture policy не ищет и не авторизует
поверхность. Указатели изображений и адресные поля исключены из native policy.

Неизменяемые code/data witnesses проверяются один раз для revision RAM;
запись в их диапазоны сбрасывает проверку. Одиннадцать невызываемых соседних
авторов удаляются целиком после полного census прямых вызовов и указателей;
их старые продолжения завершаются ошибкой. Пять полевых семейств уже принадлежат
`at1_scene_lists` и сохраняют свой `WorldDraw`, включая native clipping.

[Проверка реальных AOT авторов](../../tests/rendering/geometry/test_projected_source.py)
сопоставляет исходную и новую геометрию, все художественные поля, image/palette
callback порядок и приостановку, работу source projector и explicit surface
lifetime. Она также проверяет отсутствие output bytes/cursor/capacity changes
и отказ при потере владельца, изменённом исходнике или старом продолжении.

### Animated ribbon source

The live `2F2944` ribbon keeps its original animation update, circular history,
random-offset callbacks, cap records and VU0 projection. Its former output
reservation and packed strip disappear. `at1_ribbon_source.hpp` publishes each
completed adjacent pair as an owned four-vertex strip, preserving STQ, 24-bit
depth, fog, color and primitive policy. Four typed vertices occupy 160 extra
bytes in its EE stack frame; CPU/RAM checkpoints therefore own the previous
pair through every callback and loop suspension without a host-side ledger.
The original stack pointer and callee-saved registers are restored on return.

The actual source-body oracle checks 54 geometry scenarios, resource and
palette branches, each callback suspension, RAM/CPU checkpoint round trips,
VU/FPU effects and byte-for-byte unchanged retired output storage. The full
source code range is authenticated cold and invalidated on source writes.

### Menu and display callback records

`110080` is reached by the display callback installed at `1CD070`; menu
callbacks installed through `13CB48` reach `1115E8` and `1116B8`. These three
live authors use native rectangle and line records, including signed source
UV/position composition, smooth colors, antialias policy and draw suppression.
The textured author retains its image/palette callbacks and exact resume
labels. The old capacity checks, output templates, cursors and writes are
removed. Cold source and template witnesses authenticate the fixed policy;
the runtime never interprets those templates.

The complete raw AOT oracle compares 96 geometry cases and 16 resource cases,
including negative coordinates/UVs, both suppression bits, full depth, source
instruction budget, callback checkpoints and untouched output/SPR storage.

Frame-finish owners `106A0C` and `106B6C` keep the original game callbacks, timer rounding, frame counters and nested vblank/sleep continuations. Their SDK polls, transfer cursor reads and DMA submission calls are removed; the frame-finish source test compares both real bodies and the wrapper across timing states and CPU/RAM checkpoint resumes. Retired graphics continuations reject entry.

Effect mesh owners `181418`, `1CC874` and `1DF3AC` publish typed grid, polygon and sorted-triangle geometry. The grid author snapshots two neighboring rows or columns in source order up to its next EE preemption check or transport section boundary. The renderer expands each section into triangles, preserving alternating winding, the last vertex and per-triangle suppression. An empty row still selects the source texture. For effect 1DF3AC the source publishes 81 points and 156 faces in authored order. EE preserves the original face links and sentinel heads in guest RAM because recording and replay hash this stack even after the effect returns. A bounded source table records the original depth keys and bucket counts while those writes execute. It charges 4 cycles per sentinel and 54 cycles per face and preserves the exact next-node register at a guest suspension. Each scheduling slice publishes an ordinal range of the same immutable mesh. The native renderer orders faces by ascending depth bucket and descending authored face number for ties, and can yield between any two faces. Loading an earlier checkpoint in the old linked-list traversal finishes that invocation through its original reader. Source animation, projection and clipping retain their guest scheduling boundaries. Slot 4 selects its explicit captured-surface lease before any descriptor residency call. The final screen stage also removes 26 unreachable graphics authors after binding their complete source bodies and direct/indirect ownership census.

## Сравнение реализаций Vulkan

Семантика цвета, покрытия, порядка прозрачности и глубины принадлежит
сцене и материалу. Возможность Vulkan меняет способ исполнения, а не
порядок операций, точность или значение буфера. Ветка с local read или
interlock должна использовать тот же контракт владения; если нужного
формата, порядка или доступа нет, выполняется переносимый путь.
Производитель GPU и модель устройства сами по себе не условия выбора.
Известное исключение относится к конкретному Windows ICD AMD: interlock
выключен после воспроизведённого падения драйвера при создании pipeline.
Этот обход не меняет материал и не отключает независимые возможности
устройства; не удаляйте его по результатам llvmpipe.

Для сравнения путей используйте одинаковые входы и время выборки.
Сравнивайте RGBA, сырую и аппаратную глубину и проверяйте конфликты
синхронизации отдельно. На программном Vulkan
[сравнение сцены](../../tests/rendering/presentation/compare_visual_block.py)
проверяет результат и записывает диагностические времена и счётчики,
но не выводит коэффициент ускорения и не применяет пороги производительности.
Для замеров с `--hardware` нужны один и тот же физический адаптер, драйвер,
настройки, режим и нагрузка у baseline и candidate. Результаты разных
устройств (AMD, NVIDIA, Intel) сравнивайте внутри отдельной пары.
Таймстампы очереди запускаются отдельным прогоном, а скорость тестовой
сцены не заменяет измерения в игре.
