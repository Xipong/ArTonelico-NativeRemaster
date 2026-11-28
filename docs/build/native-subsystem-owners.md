# Владельцы нативных подсистем

Общий нативный путь разделён по владельцам поведения. Адаптер исходной игры
проверяет источник и передаёт значения; владелец подсистемы готовит результат;
существующая граница публикации принимает его целиком. Отказ не подтверждает
показ кадра и не разрешает пропустить исходного автора.

| Подсистема | Владелец | Реальный потребитель |
|---|---|---|
| Текстуры | `TextureResourceManager`, `engine/texture_resource_manager.cpp` | `EffectRenderer::Storage`: декодирование и загрузка неизменяемых HSE/TIM/RGBA-изображений, кэш, вытеснение и промежуточные color/depth targets |
| Геометрия | `SceneRenderer`, `engine/scene_renderer.cpp` | `EffectRenderer::record`, `prepare` и `prepare_direct`: HSE-части, quads, sprites, indexed meshes, проекция, scissor, последовательность проходов и неизменяемые vertex buffers |
| Alpha, depth, blend | `MaterialPipeline`, `engine/material_pipeline.cpp` | `Painter`: WGSL, bind layouts, samplers, выбор pipeline, alpha test, depth write и blend; `SceneRenderer` разрешает описанный автором материал через тот же контракт |
| HSE | `effect_recipe::Compiler`, `engine/include/at1/effect_recipe_compiler.hpp` | `runtime/include/at1_effect_recipe_binding.hpp`: подготовленный wave/mode-5 plan превращается в типизированную `effect_author::Group` |
| Шрифты | `at1::text_renderer`, `native/at1_text_renderer.hpp` | `at1_ui_text.cpp` и `at1_system_menu.cpp`: кэш глифов, outline/label layout, отрисовка имён и подписей, размещённые глифы и 4× raster |
| HUD | `at1::ui_canvas::Hud`, `native/at1_ui_canvas.hpp` | `at1_hud_gpu.inc`: состояние canvas, порядок base/overlay, frame/epoch и публикация с откатом при отказе |
| Ввод | `at1_host_input::InputDispatcher`, `host/input_dispatcher.hpp` | `window.cpp`: перевод физических событий в действия, общая очередь, menu/pointer/game dispatch, отзыв и активное устройство |
| Промежуточные кадры | [`MotionPresenter`](../../upstream/runtime/engine/motion_presenter.cpp), [`SceneMotionOutput`](../../upstream/runtime/runtime/src/gs/gpu/scene_motion_output.hpp) | `hwdraw.cpp::seal_motion` передаёт неизменяемый сценарий и цели; `gpu.cpp::present_motion` подтверждает GPU-индексы и выполняет вывод. `OrderedSceneFrame` и `MotionScene` удерживают общие постоянные ресурсы; выборки меняют только состояние камеры и экземпляров. [Окна и порядок](../rendering/presentation/presentation-timing.md) |
| Полевые авторы и pre-projection | [`native/at1_scene_lists.hpp`](../../native/at1_scene_lists.hpp), [`at1_field_camera.hpp`](../../upstream/runtime/runtime/include/at1_field_camera.hpp), [`at1_qmap_atlas.hpp`](../../upstream/runtime/runtime/include/at1_qmap_atlas.hpp) | Source hooks → постоянные локальные meshes/materials → GPU projection и упорядоченный raster. [Граница владения и точные проверки](../rendering/widescreen/native-scene-side-clip.md) |
| Частота симуляции | `host_simulation::Clock`, `host/simulation_clock.hpp` | `window.cpp::pace`: 50/60 Гц, ограниченная коррекция по аудио, состояние остановившегося устройства и deadline без накопления долга |

Пути `engine/`, `host/` и `runtime/` в таблице отсчитываются от
`upstream/runtime/`. Заголовки `native/` имеют предусмотренные зеркала в
`upstream/runtime/runtime/include/`.

## Границы и время жизни

**Ресурсы и материалы.** Ресурсный менеджер живёт в поколении renderer/device
вместе с его материалами. Публикуемое изображение неизменяемо: cache eviction
не перезаписывает текстуру уже записанного прохода. Ограничения сохраняются:
64 изображения / 32 MiB и 8 промежуточных целей / 96 MiB. Полный набор целей
проверяется до загрузки изображений. Записанный результат удерживает свои
handles при вытеснении кэша или смене поколения.

**Сцена и HSE.** `WorldResources` владеет неизменяемыми локальными meshes и материалами; реальные source writes/free/reset управляют их ревизиями. `OrderedSceneFrame` удерживает эти leases в исходном порядке. HSE и волны используют постоянные unit quads/strips, текстуры и исходные параметры позы/эффекта. Scene renderer готовит uniform ranges только при изменении состояния. Он не строит заново спроецированные вершины на каждом исходном или промежуточном кадре. Runtime binding сохраняет source callbacks и serialized continuations; исходные geometry packet writers и `ProjectionBatch` удалены.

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

**Показ и симуляция.** Motion presenter владеет разрешением на промежуточную
запись, её сроком и банковскими leases. Успешная запись команд не является
успешным present; окончательный показ и source ACK остаются у render owner.
Опоздавшее окно, разрыв непрерывности или отказ возвращают обычный выбор
исходного кадра. Simulation clock не видит FPS cap, interpolation Hz, swapchain
или motion slots. Host выполняет ожидание и сообщает состояние звукового
устройства, а период и audio-recovery policy определяет Clock.

## Что остаётся адаптерами

Это перенос обязанностей существующего нативного исполнения. Он не расширяет
допуск неподдержанных HSE-режимов и не подтверждает полноту всех сцен кампании.
DDS replacement intake и исходные GIF, VRAM и CLUT остаются ABI ресурсов,
переносов, readback и сохранений. Эти адаптеры не рисуют: все твёрдые, прозрачные,
offscreen, экранные и видео draw идут в один нативный WGPU renderer.
Для различия между нативным рисованием и переносом памяти см.
[графическое владение](../rendering/native-render-ownership.md#что-остаётся-исходным-abi).

Motion presenter выделен из существующего нативного пути. Сам перенос не
доказывает, что любой игровой кадр допускает промежуточную геометрию, и не
является измерением плавности при 240 Гц.

## Проверка

В `rendering-components.yml` существующие задания включают проверки этих
владельцев: source-free text/canvas, input dispatch и source export,
simulation clock, material color/depth и texture lifecycle на Vulkan,
scene/motion, retail HSE recipe и полную composition AOT.

Основные точечные модули: `test_native_ui_owners.py`,
`test_native_dialogue_ink.py`, `test_hud_canvas.py`, `test_native_action_queue.py`,
`test_host_input_lifecycle.py`, `test_simulation_clock.py`,
`test_engine_scene_material_wgpu.py`, `test_effect_renderer_wgpu.py`,
`test_engine_scene_motion.py`, `test_effect_recipe.py` и
`test_instrumentation_composition.py`. Runtime CMake и самостоятельные WGPU
стенды линкуют одни и те же новые реализации.

Обычный Windows PLAYER и игровой маршрут проверяются по
[правилам приёмки](../PROJECT_MAP.md#как-проверить-готовность). CPU/source и
offscreen Vulkan не заменяют этот этап.
