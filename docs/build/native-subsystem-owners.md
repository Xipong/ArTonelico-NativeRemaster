# Владельцы нативных подсистем

Общий нативный путь разделён по владельцам поведения. Адаптер исходной игры
проверяет источник и передаёт значения; владелец подсистемы готовит результат;
существующая граница публикации принимает его целиком. Отказ не подтверждает
показ кадра и не разрешает пропустить исходного автора.

Поиск production-файлов и тестов — в
[карте проекта](../PROJECT_MAP.md); реальные API/dispatch — в
[карте extension seams](native-extension-map.md). Здесь — только
инварианты на стыке producer, owner и consumer.

## Границы и время жизни

**Ресурсы и материалы.** Ресурсный менеджер живёт в поколении renderer/device
вместе с его материалами. Публикуемое изображение неизменяемо: cache eviction
не перезаписывает текстуру уже записанного прохода. Ограничения сохраняются:
64 изображения / 32 MiB и 8 промежуточных целей / 96 MiB. Полный набор целей
проверяется до загрузки изображений. Записанный результат удерживает свои
handles при вытеснении кэша или смене поколения.

**Сцена и HSE.** `WorldResources` владеет неизменяемыми локальными сетками
и материалами; реальные записи источника, free и reset управляют ревизиями.
`OrderedSceneFrame` удерживает их в исходном порядке. HSE и волны используют
постоянные quad/strip meshes, текстуры и параметры позы/эффекта. Scene renderer
обновляет изменившиеся uniforms, а не перестраивает экранные вершины.
Runtime binding сохраняет source callbacks и serialized continuations.

**Текст и HUD.** Текстовый renderer принимает decoded/placed glyphs и параметры
рисования, без чтения EE RAM. Смена шрифта сбрасывает положительный и
отрицательный кэш; удерживаемые старые glyph tiles остаются действительными.
Source adapter хранит journal, типографские роли, аутентификацию и same-tick
возврат исходной реплики. HUD adapter проверяет происхождение пакета, а canvas
владеет порядком и состоянием. Отказ renderer или выделения памяти оставляет
последний принятый canvas без изменений.

**Ввод.** Все цели получают одну последовательность действий. Dispatcher
извлекает событие до callback: открытие меню может отозвать оставшиеся игровые
и pointer-события этой же пачки. Отказ pointer-потребителя не меняет подсказки
активного устройства. Второй порт не переключает подсказки первого игрока.
SDL остаётся адаптером окна, координат и физических устройств.

**Поле до проекции.** Исходные hooks передают локальную геометрию, материалы
и камеру в постоянную сцену. [Граница полевых адаптеров](../rendering/widescreen/native-scene-side-clip.md)
определяет игровую видимость, GPU-проекцию и picking.

**Показ и симуляция.** `MotionPresenter` и `SceneMotionOutput` владеют допуском
позы, сроком, GPU receipts и банковскими leases. `hwdraw.cpp::seal_motion`
удерживает `OrderedSceneFrame`, color/depth и материалы. Новая выборка
использует те же сетки и меняет состояние камеры и экземпляров.
`gpu.cpp::present_motion` проверяет индексы и выполняет необязательный вывод,
без source ACK. Симуляция не видит FPS cap, interpolation Hz или swapchain;
host сообщает состояние аудиоустройства, а период и recovery policy
определяет Clock. [Окна и порядок](../rendering/presentation/presentation-timing.md#ordered-model-motion-admission).

## Что остаётся адаптерами

Это перенос обязанностей существующего нативного исполнения. Он не расширяет
допуск неподдержанных HSE-режимов и не подтверждает полноту всех сцен кампании.
DDS replacement intake и исходные GIF, VRAM и CLUT остаются ABI ресурсов,
переносов, readback и сохранений. Эти адаптеры не рисуют: все твёрдые, прозрачные,
offscreen, экранные и видео draw идут в один нативный WGPU renderer.
Для различия между нативным рисованием и переносом памяти см.
[графическое владение](../rendering/native-render-ownership.md#что-остаётся-исходным-abi).

Допуск отдельных сцен не доказывает полноту промежуточной геометрии во
всей кампании или плавность при 240 Гц.

## Проверка

В `rendering-components.yml` существующие задания включают проверки этих
владельцев: source-free text/canvas, input dispatch и source export,
simulation clock, material color/depth и texture lifecycle на Vulkan,
scene/motion, retail HSE recipe и полную composition AOT.

Основные точечные модули: `tests/ui/test_native_ui_owners.py`,
`tests/ui/test_native_dialogue_ink.py`, `tests/ui/test_hud_canvas.py`, `tests/input/test_native_action_queue.py`,
`tests/input/test_host_input_lifecycle.py`, `tests/rendering/presentation/test_simulation_clock.py`,
`tests/rendering/materials/test_engine_scene_material_wgpu.py`, `tests/rendering/effects/test_effect_renderer_wgpu.py`,
`tests/rendering/presentation/test_engine_scene_motion.py`, `tests/rendering/effects/test_effect_recipe.py` и
`test_instrumentation_composition.py`. Runtime CMake и самостоятельные WGPU
стенды линкуют одни и те же новые реализации.

Обычный Windows PLAYER и игровой маршрут проверяются по
[правилам приёмки](../testing/portable-validation.md). CPU/source и
offscreen Vulkan не заменяют этот этап.
