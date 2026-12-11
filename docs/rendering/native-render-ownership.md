# Нативное владение графикой

EE исполняет игровые обновления и публикует типизированные World/Screen draws,
ресурсы и границы времени. Рендерер хранит постоянную геометрию, выбирает
игровое время и вычисляет изображение через Vulkan. Камера, поза, свет и
фаза эффекта меняются независимо от mesh и материала.

[Карта кода](../PROJECT_MAP.md) · [Тайминг показа](presentation/presentation-timing.md) · [Запуск шейдеров](scene/shader-startup.md)

## Владельцы и порядок

| Область | Владелец и представление |
|---|---|
| Ресурсы мира | `native/at1_geometry.hpp::WorldResources` хранит immutable geometry/material/part leases и индекс зависимостей от записей RAM |
| Источники сцены | `at1_scene_source.hpp` передаёт `WorldGeometry`, `WorldMaterial`, `WorldModelState`, `WorldDraw`. `at1_scene_lists.hpp` связывает HiP, Qmap, пол и окружение с их ресурсами |
| Экран | `at1_screen_source.hpp`, `at1_screen_material_source.hpp` и `at1_screen_record_source.hpp` передают typed draw и отдельные команды материала в исходном порядке |
| Проецируемые формы | `at1_projected_source.hpp`, `at1_geometry_record_source.hpp`, `at1_ribbon_source.hpp` и `at1_animated_strip_source.hpp` передают точные исходные вершины и выбранные ресурсы. [Нативные эффекты](native-effect-geometry.md) дополнительно удерживают точки до проекции, проверенную камеру и поколение объекта для выборки между тиками |
| Состояние | `at1_visual_state.hpp`, `at1_field_camera.hpp`, `at1_scene_camera.hpp`, `at1_hip_game_pose.hpp` публикуют кривые, скелеты и отдельные игровые матрицы picking |
| Изображения | `at1_texture_manager.hpp`, `at1_hip_textures.hpp`, `native_image_resources.hpp` и `native_image_binding.hpp` публикуют image/mip/palette revisions |
| Цвет и глубина | `at1_display_resources.hpp` и `at1_surface_resources.hpp` создают ColorId/DepthId. `render/gpu/scene/surfaces.cpp` связывает их с нативными attachments |
| Доставка и выборка | `renderer.cpp`, `queue.hpp` и `ordered_pages.hpp` доставляют команды. `OwnedScene::record_at` и `VisualSceneOutput` закрепляют порядок, параметры и leases изображения |

Обязательные записи получают место в растущем SPSC-журнале. `try_post`
ограничивает допуск 4096 непрочитанными командами. Маркер World владеет
работой, её ресурсами и курсором частичной доставки до `pop`. VBlank
обновляет отдельный счётчик. `post_present` закрепляет снимок на позиции
после предыдущих команд. Смена поколения оставляет старые версии доступными
уже опубликованным снимкам. Частичная загрузка ELF отзывает перекрытые
диапазоны. Команды flush, checkpoint и reset соблюдают тот же порядок.

Версии камеры, поз, атласа HUD и материалов публикуются через `PublishedLease`.
Две последовательные команды могут делить immutable lease. При остановке
потребителя уникальные обязательные версии остаются живы до обработки.
Плотные Screen/UI RGBA делят резидентный бюджет 35 МиБ. Следующие immutable
буферы передаются storage worker, который пишет сегменты до 70 МиБ.
Графический поток может забрать исходные байты до записи или прочитать
готовый сегмент. Замерять `resident`, `pending`, `peak_pending`, `written`
и `failures` отдельно. Остановленный диск оставляет pending bytes в RAM.

## Подготовка геометрии, текстур и материалов

- Проверяйте и декодируйте постоянные meshes при создании. Запись RAM
  ищет пересечения в адресном индексе, одинаковые байты сохраняют revision.
  `WorldMeshCache` делит неизменяемые GPU-страницы по идентичности геометрии.
  Записанный кадр удерживает собственные page leases даже после free/retire.
- HiP сохраняет порядок callbacks, секций, strip/fan и глубинных ключей.
  Равные ключи обходятся в обратном порядке вставки. Материал объединяет
  родительские и выбранные поля при первом чтении. Bank8 удерживает исходное
  окно вершин, камеру, позу и материал. Точный CPU endpoint и graphics
  resident публикуются независимо. [HiP и Bank8](scene/model-resource-lifetime.md).
- Qmap объединяет последовательные размещения с общей камерой до границы
  команды. Материал хранит ячейку атласа. Смена камеры сохраняет идентичность
  экземпляра. Slot 2/3 выбирает display bank, slot 4 удерживает конкретный
  capture owner. Type 50/51 сохраняет порядок material row, additive,
  repeat/reset и source-over. [Qmap и пол](widescreen/native-scene-side-clip.md).
- TIM2 сохраняет CPU allocation/load callbacks и точный выбор банка.
  Публикуйте линейные изображения и палитры с версиями ожидающих GPU-записей
  соответствующих байтов. Связывайте готовность с публикацией и сбрасывайте
  её на retire, повторном конструкторе, замене RAM или эпохи storage.
  [Исходные изображения и палитры](scene/native-image-resources.md).
- `native_pc_material.hpp` задаёт blend, coverage, depth compare и channel mask.
  Fog, tint, alpha reference и opacity входят в параметры draw. Opacity 128
  даёт blend weight 1 при сохранённом alpha byte 128. Dual source разделяет
  значения, а раздельная запись alpha использует исходные coverage и depth.
- Для FB_ONLY сохраняйте непересекающиеся opaque/fringe coverage и их записи
  цвета/глубины. Сужайте scissor Qmap по поддержке билинейно выбранной
  альфы только при доказанном сохранении результата. Границы зависят от
  версии image/palette, адресации, UV и mip. Сохраняйте STQ/Q, окклюзию,
  порядок и логические ячейки линий. Допуск аппаратного цвета — соседний
  уровень RGB. [Проверка alpha support](../../tests/rendering/geometry/test_qmap_alpha_support.py).

## Исполнение Vulkan

[Vulkan](../../upstream/runtime/engine/vulkan/) владеет устройством, памятью,
очередью, pipelines и swapchain. C++-владельцы задают доступ к ресурсам
и порядок. Dynamic rendering использует SPIR-V, собранный и проверенный
при сборке. Layout задаётся явно и проверяется reflection. Descriptor set
удерживает immutable список ресурсов. Recorded work удерживает его до
завершения конкретной submission по timeline.

Устройство делит descriptor/pipeline layouts по полному неизменяемому
интерфейсу. Независимые владельцы с одинаковыми bindings используют общий
native layout и descriptor pools. Реестр хранит слабые ссылки; время жизни
задают реальные descriptor sets, pipelines и записанные команды.

Encoder хранит последние явные обращения по buffer и диапазонам image.
Независимая передача не возвращает чужие ресурсы в исходное состояние.
Следующий потребитель получает зависимость от последнего использования;
неявные shader/vertex readers и завершение записи публикуют оставшиеся
зависимости в стабильное состояние ресурса. Отмена encoder освобождает
локальную запись; незапущенные переходы не меняют состояние GPU. [Точные границы интерфейсов и
доступа](scene/native-resource-lifetimes.md#интерфейсы-и-зависимости-vulkan).

`source_record.cpp` сохраняет ordered cursor, смену банков и границы feedback;
`visual_record.cpp` выбирает время сцены, retained prefix и области повреждения.
Оба используют `OwnedScene::record` для привязок, snapshots, Field и raster draws.
Исходная запись заимствует готовые CPU/GPU operands и свой временный workspace;
она сохраняет доказанную область прохода и смещения исходной Field arena.
Удерживаемая сцена владеет своими operands и планом повторной выборки.
Общий `RasterRecorder` исполняет проход и color/conditional-depth draws.

При подготовке retained tape сцена один раз составляет список зависимых от
времени operands. Повторная выборка того же владельца обходит этот список.
`SceneSampleScope` удерживает одно численное наблюдение каждого World draw
для проверки переиспользования, выбора префикса и записи одного визуального
кадра. Следующий кадр и физическая запись источника получают независимые
наблюдения, даже если игровое время совпадает.

Сохранённый префикс содержит упорядоченные неизменные Screen и World draws
и заканчивается на границе World. Его восстановление переносит RGBA, R32
и D32 вместе; исходные Screen-ординалы и World-позиции продолжаются после
пропущенного растра. Захват становится доступен только после допуска
отправки. Изменение operands, начальных attachments или feedback-зависимости
отзывает переиспользование. [Пиксельные проверки исходного и визуального
кадра](../../tests/rendering/presentation/native_motion_prefix_vulkan.cpp).

Подготовка indirect-команд группирует входы по страницам и необходимости
проверять видимость. Фиксированный блок использует готовые команды и
identity-список экземпляров; compute обрабатывает динамические блоки.
Разделение подготовки сохраняет исходный порядок растровых команд.

| Память | Контракт |
|---|---|
| Device | Обновление явной передачей или compute. UV compute публикует данные перед raster scope |
| Upload | Запись нового диапазона в mapped arena, `BufferFlush` перед submit, освобождение по timeline или при отмене |
| Readback | Постоянная mapping, ожидание producing submission, `BufferInvalidate` перед чтением |

Обычные материалы пишут прямо в color + D32. Реальная обратная связь
удерживает снимок предыдущего результата для конкретного потребителя.
Local read, interlock и переносимые варианты сохраняют цвет, покрытие,
глубину и порядок слоёв. Выбор зависит от возможностей Vulkan. Известный
сбой pipeline отключает interlock на конкретном Windows AMD ICD.
Depth owner экспортирует R32 только для запроса raw depth/checkpoint.
Сохраняйте старшие биты Z32, где их читает материал. При resize или загрузке
state перепривязывайте поверхность по ID новой эпохи. [Время жизни ресурсов](scene/native-resource-lifetimes.md) ·
[Команды и WSI](presentation/presentation-timing.md#команды-vulkan-и-владение-swapchain).

## RGB24, capture и гостевая RAM

EE публикует логическую RGB24-запись с квитанцией производителя и точными
регистрами, циклами и диапазонами. Последний писатель владеет каждым байтом.
Частичная замена сохраняет смещения оставшихся участков. Сделайте точные
байты доступными на первом обязательном чтении пересекающегося диапазона;
дамп и checkpoint читают весь действующий образ.

RAM/replay удерживают только `CaptureByteReceipt`; backdrop/display —
`CaptureReceipt` с растровым lease. При точном совпадении меню выбирает
исходный растр, при редактировании готовит RGB24 изменённой полосы. Опрашивает
Vulkan и готовит mapping владелец отправки. EE ждёт только подтверждённую
submission конкретного обязательного чтения. `GraphicsReleaseQueue` передаёт
освобождение capture/UV ресурсов владельцу отправки без lock драйвера на EE.
[Дисплей](presentation/native-display-resources.md) · [Переход](../runtime/native-new-game-transition.md).

## Проверка визуальной сцены

| Участок | Что сверять |
|---|---|
| HiP и глобальная карта | Топологию, UV, преобразования, порядок граней и камеры. При повторном использовании результата проверить совпадение входов и clipping |
| Field и Qmap | Покрытие при смене палитры, фильтрации и зеркальном UV. Проверить цвет и глубину на пустой области, посчитать работу вместе с командами отсечения |
| Позы и интерполяция | Промежуточное время, первый кадр после склейки, независимые скелеты и совпадение picking с изображением |
| Бой, Screen и текст | Порядок прозрачных слоёв, destination feedback, прокрутку, смену языка. Проверить открывшиеся области после перемещения или удаления элемента |
| Ролики и переходы | Начало, пропуск, конец и восстановление. Сверить frame decoder, итоговое изображение, события и звук |

## Исходный ABI и проверка

Игровой AOT сохраняет аллокации, callbacks, сортировку, culling, наблюдаемые
регистры и продолжения. `graphics_sync` обслуживает EE CSR/IMR, field и VBlank.
VIF1 сохраняет control/IRQ, DIRECT отвергается до чтения payload. DMA2 и FIFO
отвергают raw graphics work. DMA8/9 обслуживают CPU Scratchpad. Сохранение
состояния v61 удерживает PC/SP/RA, исходный поток, фазу и незавершённые
записи; возобновление продолжает их с той же игровой границы.

Проверяйте source witnesses и их инвалидирование при записи кода. Для
исходных проекторов сопоставляйте vertices, материал и порядок callbacks на
каждой границе приостановки. Для `156B64` выбранный TEX0 закрепляется на
`156CC4`, а незавершённый draw сохраняет готовый префикс через checkpoint.
Поверхность удерживается через lease; неизменный ID изображения может иметь
новую версию. Физический alias после отзыва TIM2 остаётся открытым для
доказательства реальным игровым маршрутом. [AOT-проекторы](../../tests/rendering/geometry/test_projected_source.py) ·
[Исходный material row](../../tests/rendering/materials/test_pipe_source_material.py).

- Проверить control/IRQ, DMA, Scratchpad, отказ raw graphics и checkpoint через [graphics sync](../../tests/runtime/test_graphics_sync.py).
- Сравнить независимое RGBA/D32, integer depth, coverage, PABE и порядок слоёв через [native materials](../../tests/rendering/materials/test_native_pc_material.py) и [Vulkan fixtures](../../tests/rendering/materials/test_engine_scene_material_vulkan.py). Проверить готовность и lifetime через [resource runtime](../../tests/rendering/resources/test_native_resource_runtime.py).
- Сверить точные байты framebuffer и обе глубины на одной сцене с одним временем выборки. Для скорости использовать парные прогоны на одном физическом GPU с одинаковым драйвером. [Модули сцены](../../tests/rendering/presentation/compare_visual_block.py) · [Маршрут PLAYER](../testing/native-player-baseline.md).

[История миграции и адреса исходных авторов](https://github.com/Xipong/ArTonelico-NativeRemaster/blob/c2959a9cdb2577360f754fb937be908ee842001c/docs/rendering/native-render-ownership.md).
