# Нативное владение графикой

Мировая сцена хранит исходную локальную геометрию и неизменяемые материалы в постоянных GPU-ресурсах. Камера, матрица экземпляра, состояние анимации и параметры эффекта отделены от геометрии. Исходный кадр и промежуточная выборка обращаются к тем же ресурсам. Изменение камеры не создаёт GIF-пакеты, не запускает CPU-проекцию вершин и не загружает сетку повторно.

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
| Очередь | `renderer.cpp`, `scene_stream.hpp`, `queue.hpp` | Типизированные FIFO-слоты удерживают ресурсы до потребления маркера; заполнение ждёт освобождения конкретного слота, обычное потребление не будит автора |
| GPU-геометрия | `hwdraw.cpp`, `hwdraw.wgsl` | Постоянные локальные атрибуты и индексы, GPU-трансформация, проекция, source clipping, integer depth и материалы |
| HSE, спрайты и волны | `engine/scene_renderer.cpp`, `wgpu_scene.cpp`, `material_pipeline.cpp` | Общие постоянные quad/strip meshes, исходные параметры позы и эффекта, обновление только изменившихся uniform ranges |
| Промежуточные кадры | `OrderedSceneFrame`, `MotionScene`, `MotionPresenter` | Удерживаемая упорядоченная сцена, выборка камеры и динамического состояния, отдельные color/depth targets и сроки показа |
| Текстуры | `at1_texture_construction_source.hpp`, `at1_texture_manager.hpp`, `at1_hip_textures.hpp`, `native_image_resources.hpp`, `native_image_binding.hpp`, `native_texture_cache.hpp` | Исходные image/mip/palette IDs, неизменяемые revisions, resident stock/HD images и leases записанных кадров. Шесть TIM-конструкторов и преобразование палитры FONT01 при cold start сохраняют исходные CPU allocation/conversion и channel/alpha math. Initial image и palette banks публикуются прямо; готовность, retire и повторное использование принадлежат нативному владельцу, без VRAM allocation, LRU, SDK envelope, TEXFLUSH и DMA |
| Основной дисплей | `at1_display_resources.hpp`, `at1_display_source.hpp` | Две цветовые Surface ID, общая Depth ID, исходный bank switch и типизированная очистка |
| Поверхности эффектов | `at1_surface_resources.hpp`, `at1_surface_source.hpp` | Неизменяемые color/depth leases, явные создание, выбор, очистка и освобождение; выборка по SurfaceId |
| Захват перехода | `at1_native_capture_source.hpp`, `native_surface_capture.inc` | Исходный выбор SurfaceId для каждого тайла, линейный RGB, immutable color lease и независимость от packed VRAM |
| Смена размера поверхностей | `native_surface_resample.hpp` | Прямой перенос нативного цвета, integer depth и float depth с сохранением проекции |

## Подготовка и передача исходного кадра

`WorldResources` строит адресный индекс при регистрации, изменении размера и освобождении исходного ресурса. Небольшая запись RAM проверяет кандидатов в затронутых 256-байтных ячейках; точное пересечение диапазонов определяет dirty update. Большая запись проходит каждый ресурс страницы один раз. Вложенные модельные части и разные представления одного диапазона сохраняют собственные зависимости.

Один исходный экземпляр HiP владеет неизменяемыми матрицами, освещением и blend-параметрами. Его меши разделяют lease до смены коэффициентов или UV-источника. Следующий экземпляр заново считывает RAM, даже если адреса прежние. Ни сравнение float, ни номер кадра не удостоверяют неизменность игровых данных.

Параметры камеры, позы и модели занимают новые неизменяемые slices `NativeParameterArena`. CPU собирает соседние slices и загружает диапазон страницы перед передачей её encoder на исполнение. Ранее записанные адреса не перезаписываются; GPU-результаты UV сохраняют отдельный порядок. Даже повторное использование параметров после отказа необязательной записи требует публикации ещё не загруженного диапазона.

Буфер материала разделяется только при точном равенстве нормализованных параметров в пределах одного устройства. Индекс удерживает слабые ссылки и ограничен по числу ключей. Текстурные, палитровые и decode-состояния остаются у экземпляров: общий неизменяемый буфер не объединяет изменяемые ресурсы.

Нативный render pass продолжается через соседние независимые draw. Его закрывают реальные зависимости чтения/записи, смена attachments или граница ограниченного encoder. Ограничение lookahead не превращается в искусственный разрыв каждые 32 объекта. Материалы мира с точно представимыми операциями записывают результат непосредственно в color/depth attachments. Порядок прозрачных слоёв, реальные color/depth snapshots и обязательные передачи сохраняются.

Упорядоченные группы мира собирают выборку в одну общую арену `field_samples` и публикуют метку вместе с каждой выборкой. Resolve принимает lane только при совпадении метки, поэтому lane с чужой меткой или с нулём отвергается так же, как незаписанный. Владелец encoder переносит между своими границами непрерывный уже затираемый префикс арены (`WorldFieldDomain` и `field_clear::Prefix`) и запрашивает только рост сверх него; полное затирание остаётся на смену encoder и на заворот метки, после которого выданная метка уже использовалась в этом encoder. `AT1_WORLD_FIELD_CLEAR_QA=1` выключает метки, `AT1_WORLD_FIELD_COPY_CLEAR_QA=1` заменяет compute-затирание копированием, `AT1_WORLD_FIELD_FRESH_DOMAIN_QA=1` начинает каждую границу с пустого домена.

Нативный renderer находится в `upstream/runtime/runtime/src/render/`; `engine/` отсчитывается от `upstream/runtime/`. Адаптеры из `native/` подключаются напрямую в runtime и SOURCE, без копий в `runtime/include/`. [Точные маршруты по файлам](../PROJECT_MAP.md).

## Native jobs и граница EE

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

Создание ресурса проверяет и декодирует локальные вершины один раз. Обычная публикация проверяет только lease и параметры экземпляра. Статический ресурс не перечитывается целиком для каждого кадра. Записи гостевой памяти сначала проходят дешёвую проверку затронутых страниц; только пересекающиеся ресурсы помечаются изменёнными. Повторная запись тех же байтов сохраняет прежний ресурс.

Реальное освобождение SDK-блока отзывает все пересекающиеся ресурсы. Перезапуск мира и загрузка сохранения меняют эпоху до изменения исходной RAM. Сохранение без загрузки, обычный yield и продолжение кадра не уничтожают постоянные сетки. Уже записанный GPU-кадр удерживает собственные ссылки до окончания использования, поэтому переиспользование исходного адреса не меняет старую выборку.

Пять исходных семейств Qmap публикуют world objects напрямую. Пол и окружение используют те же постоянные ресурсы. Адаптер Qmap передаёт границы ячейки атласа вместе с материалом конкретного объекта. Общая сетка сохраняется при смене дескриптора ячейки. Исходные callbacks материалов и продолжения остаются на прежних игровых границах. Размещения декораций и фонов удерживают версию экземпляра. Ревизии исходных диапазонов помечают изменённые tint, позу, геометрию, TEX0 и выбор CLUT. Новая камера не меняет версию экземпляра. Последовательные размещения с общей камерой передаются одним сообщением. Неизменившаяся группа использует прежний список экземпляров. Операция между размещениями или публикация очереди завершает группу на фактически посещённом префиксе. Упорядоченная публикация применяет запись текстурного состояния для следующих авторов. Пересекающий плоскости пол клиппируется один раз на сочетание геометрии, модели и плоскостей. Прямой и промежуточный проходы удерживают готовые позицию и STQ в пределах жизни сетки.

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

HiP подготавливает части в исходной фазе загрузки Shape и сразу передаёт новые сетки через `world_mesh_prepare`. Планарные позиции, нормали, STQ и цвета сохраняются без экранной проекции. Холодная подготовка учитывает исходный порядок секций и границы разбиения, включая повторяемые вершины strip/fan. На кадре читаются hierarchy/model, camera, lights, коэффициенты материала и blend matrices; неизменные сетки не публикуются повторно.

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

UV-анимация bank8 сохраняет исходную историю 1024 пар параметров, полный оборот адресов и незаписанные остатки предыдущих частей. Вычисляемая зависимость описывает конкретную локальную вершину и её исходное состояние; GPU разрешает только реально прочитанные значения в числовые leases. Это часть параметров общей сцены, без повторной подготовки геометрии или исполнения VU. Состояние сохраняет числовую историю и сторону следующего исходного блока; readback этой истории нужен только при сохранении. Подробности — в [контракте моделей](scene/model-resource-lifetime.md).

## Точность изображения

Нативные шейдеры сохраняют STQ/Q, исходное округление координат, 24-битную integer depth, alpha test, framebuffer masks, CLUT/TEXA и порядок прозрачных слоёв. Отражённые панорамы и исходная affine-камера Qmap имеют отдельные точные source rules. Нативная широкая апертура применяется к мировой сцене; частичный scissor сохраняет исходный смысл.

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

Обычное изображение хранится в sampled RGBA8, включая развёрнутую палитру. Готовые DDS BC1/2/3 используют сжатые GPU-форматы на поддерживаемом устройстве. Аппаратная выборка применяется там, где допустимо её округление. Обычный и промежуточный кадр используют image/palette leases своих публикаций. Повторные байты
сохраняют ресурс, изменённый источник создаёт revision. Чтение поверхности
выбирается по SurfaceId и отделяется от следующей записи через COW.

## Динамика и промежуточные кадры

Актёры и HSE передают параметры локальной позы, billboard basis, текстуры и материала. Волны и mode5 передают фазу, амплитуду, размеры, порядок полос и камеру. Постоянный quad/strip mesh используется и для исходного, и для промежуточного изображения. CPU-проекция и запись геометрических пакетов этих авторов больше не исполняются.

`OrderedSceneFrame` удерживает исходный порядок world objects, эффектов, clears и необходимых операций поверхности. Узлы соответствуют друг другу по идентичности экземпляра, ресурса и эпохи. Выборка меняет камеру и динамическое состояние этих узлов; геометрия не восстанавливается из двух последовательностей draw-команд. Порядок операций и зависимости чтения определяются при запечатывании кадра. Подходящие перемещения моделей и billboard anchors используют резидентные пары поз и коэффициент интерполяции в vertex shader. Пакеты остальных параметров используют staging, освобождаемый по GPU fence. Растровые вершины удерживаемых команд записываются сразу в общий диапазон, который загружается при подготовке пары. Исходные и промежуточные кадры эффектов исполняют один список проходов. Выборка подставляет целевую поверхность и изменившиеся параметры спрайтов по соответствиям, рассчитанным для пары кадров.

Для поддерживаемых source-over материалов эффекты пишут float и точную глубину в одном проходе. Владелец поверхности допускает этот путь при согласованной исходной паре глубины в 24-битном диапазоне. Подходящий эффект без очистки и чтения предыдущего цвета может продолжить проход World с теми же тремя attachments. Копии, чтение точной глубины и смена физической цели определяют границы прохода. Остальные записи согласуются по прежней формуле с сохранением значимых старших битов. В исходном кадре согласование можно пропустить перед полным замещением той же физической плоскости внутри записи, если промежуточных exact-Z читателей нет. При воспроизведении целочисленная плоскость нужна до последнего читателя. Выходной кадр отдаёт цвет и float-глубину.

UI, видео и операции поверхностей сохраняют свои места в общем порядке. Разрыв, замена ресурса и переход между сценами не интерполируются как движение старого объекта. [Показ и дедлайны](presentation/presentation-timing.md#ordered-model-motion-admission) остаются отдельными от владения геометрией.

## Color/depth, feedback и capture

Графические draw используют именованные нативные attachments. ColorId и
DepthId определяют владельца; source register bits задают только материал.
Самочтение удерживает цвет после предшествующей записи. Integer Z и hardware
depth синхронизируются у depth owner. Capture получает RGB напрямую из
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

Игровой AOT продолжает обновлять объекты, анимации, сортировку, видимость, память и callbacks. Матрицы и bounds, которые читает игровая логика, сохраняются. Порядок моделей хранится компактно по глубине и исходной позиции. Состояние v26 сохраняет незавершённые проходы сортировки, включая текущую позицию и фазу. Serialized continuation state не повторяет уже выполненный callback после yield или восстановления состояния.

Исходные format, alpha, depth и sampling значения переводятся в нативные
материалы у конкретных авторов. EE CSR/IMR, field и Vblank остаются игровой
синхронизацией в `graphics_sync`. Эмуляция FINISH/SIGNAL, BUSDIR, графические
регистровые вершины, VRAM и CLUT-память удалены. Графический payload не проходит VU/VIF/DMA/GIF assembler;
единственный raster pass выполняет WGPU. `native_canvas.wgsl` обслуживает
canvas; transfer/CLUT/resolve shader и raw command execution удалены.

Обычные SDK DMA helpers остаются для реальных CPU-операций. В частности,
`365A68`, `365B40`, `365BC8` и `365C10` сохраняют и возвращают Scratchpad через
каналы 8/9 в файловом middleware. Это перенос байтов CPU; он не создаёт
изображение и не передаёт графические команды. Проверка
[`test_graphics_sync.py`](../../tests/runtime/test_graphics_sync.py) исполняет
эти каналы через production DMAC и отдельно требует отказа на снятых
графических входах.

## Проверка

- [Qmap и пол](widescreen/native-scene-side-clip.md), [HiP](scene/model-resource-lifetime.md) и [HSE/частицы](hse/ordered-pose-handoff.md): исходные авторы, продолжения, dirty/free/reuse и сравнение RGBA/depth с независимой арифметикой.
- [`test_scene_transport.py`](../../tests/test_scene_transport.py) и [`test_native_resource_runtime.py`](../../tests/rendering/resources/test_native_resource_runtime.py): порядок доставки, итоговые байты и время жизни загрузок. [`test_engine_scene_material_wgpu.py`](../../tests/rendering/materials/test_engine_scene_material_wgpu.py) проверяет цвет и глубину через реальный readback, [`test_pc_scene_pabe.py`](../../tests/rendering/materials/test_pc_scene_pabe.py) — PABE.
- `--scene-audit`: `native` обозначает выбор готовой нативной цели. Метки аудита не считают draw, completion или аппаратный scanout.

В [игровом прогоне](../testing/native-player-baseline.md) отдельно измеряются интервалы исходных кадров при 60 Гц и успешные показы с интерполяцией при 360 Гц рантайма. Физическая развёртка и FreeSync проверяются на активном дисплее.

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

Effect mesh owners `181418`, `1CC874` and `1DF3AC` publish typed grid, polygon and sorted-triangle geometry. Original animation, projection, clipping, sorting and CPU-retained records continue in their authored order; native vertices live in checkpointed EE frames. Slot 4 selects its explicit captured-surface lease before any descriptor residency call. The final screen stage also removes 26 unreachable graphics authors after binding their complete source bodies and direct/indirect ownership census.
