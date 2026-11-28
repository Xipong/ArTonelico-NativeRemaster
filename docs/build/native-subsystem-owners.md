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

**Сцена и HSE.** Компилятор рецептов знает HSE-план, scratch generations и
проекцию исходного автора. Scene renderer получает обычную группу surfaces,
images и passes; ID конкретного игрового эффекта ему не нужен. Runtime binding
по-прежнему владеет проверкой исходного AOT, source assets, continuation и
игровыми побочными эффектами. Binding передаёт уже подготовленный plan;
повторного планирования этой же группы нет. Геометрия и порядок проходят
подготовку до записи команд; неполная группа не публикуется. Scene renderer
также владеет кэшем восьми vertex streams, append-only страницами по 64 KiB
и отдельной mapped-загрузкой. Точное сравнение вершин защищает повторное
использование от совпадения хеша; опубликованные recordings удерживают свои
buffer/range при вытеснении, смене страницы и разрушении владельца.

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

**Поле до проекции.** [`at1_scene_lists.hpp`](../../native/at1_scene_lists.hpp),
[`at1_field_camera.hpp`](../../upstream/runtime/runtime/include/at1_field_camera.hpp)
и [`at1_qmap_atlas.hpp`](../../upstream/runtime/runtime/include/at1_qmap_atlas.hpp)
обслуживают исходные hooks камеры, clip и packet author до упорядоченного
растра. [Граница полевых адаптеров](../rendering/widescreen/native-scene-side-clip.md)
отделяет эту работу от полного world-space snapshot.

**Показ и симуляция.** [`MotionPresenter`](../../upstream/runtime/engine/motion_presenter.cpp)
и [`SceneMotionOutput`](../../upstream/runtime/runtime/src/gs/gpu/scene_motion_output.hpp)
владеют допуском позы, сроком, GPU receipts и банковскими leases.
`hwdraw.cpp::seal_motion` сохраняет неизменяемые команды, color/depth и
материалы. `ScenePlayback` обслуживает полностью authored poses,
`NativeMotionReplay` — допущенный смешанный путь. `gpu.cpp::present_motion`
проверяет индексы и выполняет необязательный вывод, без source ACK.
Симуляция не видит FPS cap, interpolation Hz или swapchain; host сообщает
состояние аудиоустройства, период и recovery policy определяет Clock.
[Окна и порядок](../rendering/presentation/presentation-timing.md#ordered-model-motion-admission).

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
`tests/rendering/materials/test_engine_scene_material_wgpu.py`, `test_effect_renderer_wgpu.py`,
`tests/rendering/presentation/test_engine_scene_motion.py`, `test_effect_recipe.py` и
`test_instrumentation_composition.py`. Runtime CMake и самостоятельные WGPU
стенды линкуют одни и те же новые реализации.

Обычный Windows PLAYER и игровой маршрут проверяются по
[правилам приёмки](../testing/portable-validation.md). CPU/source и
offscreen Vulkan не заменяют этот этап.
