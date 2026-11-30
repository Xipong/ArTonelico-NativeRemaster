# Карта Ar tonelico Native Remaster

[Инструкции для агентов](../AGENTS.md) · [Направление проекта](../PROJECT_DIRECTION.md) · [Условия релиза](RELEASE_SCOPE.md) · [Сборка](../SOURCE-BUILD.md) · [Проверки](testing/portable-validation.md)

## Что исполняется

Embedded PLAYER → SDL2 host / clock → EE AOT и нативные игровые операции → source adapters и ещё живой GIF/DMA/GS ABI → WGPU scene/material renderer → presentation.
Мировые авторы передают локальные сетки и материалы в постоянную сцену; исходный кадр и промежуточные позы используют общие GPU-ресурсы.
Нативные ресурсы, UI, ввод и звук имеют собственных потребителей; ISO нужен для офлайн-импорта, не для запуска. Нативный draw не удаляет исходный ABI, а PCM-вывод не удаляет SPU2.
Игровые тики, новые изображения, успешные presents и физическая развёртка — разные метрики.

## Найти владельца

- Список доменов — `python tools/locate.py`.
- От симптома к владельцу — `python tools/locate.py "мерцает худ"`.
- От символа к определению — `python tools/locate.py --symbol scene_dialogue_end`.
- От файла или каталога к домену — `python tools/locate.py --path native/at1_dialogue_scene.hpp`.
- Ближайшие проверки — `python tools/locate.py --tests presentation`.

Маршруты хранятся в [config/code-owners.json](../config/code-owners.json). После изменения реестра обнови карту через `python tools/locate.py --write-map` и проверь её через `python tools/locate.py --check`.

<!-- Generated from config/code-owners.json. Do not edit owner routes manually. -->

## Домены

- [`geometry`](#geometry) — Поле, декорации, геометрия и clipping
- [`render`](#render) — Материалы, alpha, depth и порядок рисования
- [`textures`](#textures) — Текстуры, CLUT, UV, атласы и версии
- [`memory`](#memory) — DMA, VRAM, alias, feedback, offscreen и readback
- [`presentation`](#presentation) — FPS, stalls, очередь GPU, кадры и ACK
- [`motion`](#motion) — Интерполяция движения, камера, постоянная сцена и частота вывода
- [`models`](#models) — Модели, HiP, skinning, анимация и lifetime
- [`hse`](#hse) — HSE, VFX, боевые частицы, mode 5/17 и волны
- [`ui`](#ui) — HUD, диалог, шрифты, кириллица и UI layout
- [`portraits`](#portraits) — Портреты, рамки реплик и широкая апертура кат-сцен
- [`input`](#input) — Мышь, клавиатура, gamepad и выбор боевой цели
- [`settings`](#settings) — Запуск, настройки, DPI, язык и транзакции меню
- [`movies`](#movies) — Ролики, титульные фоны и переходы
- [`runtime`](#runtime) — EE/VU0, AOT, RAM, guest scheduling и сохранения
- [`resources`](#resources) — Архивы, компоненты, ресурсы и загрузка
- [`audio`](#audio) — Музыка, звук, ADX, loop и SPU2 (живой владелец)
- [`build`](#build) — Build, SOURCE, PLAYER, hooks, mirrors

<a id="geometry"></a>

### Поле, декорации, геометрия и clipping

- **Владельцы:** [`native/at1_scene_lists.hpp`](../native/at1_scene_lists.hpp) :: `field_list`, `render_field_polygon`; [`native/at1_geometry.hpp`](../native/at1_geometry.hpp) :: `WorldResources`, `world_allocation_freed`; [`upstream/runtime/runtime/include/at1_qmap_atlas.hpp`](../upstream/runtime/runtime/include/at1_qmap_atlas.hpp) :: `render_world`; [`upstream/runtime/runtime/include/at1_field_camera.hpp`](../upstream/runtime/runtime/include/at1_field_camera.hpp) :: `load_floor_basis`; [`native/at1_widescreen.cpp`](../native/at1_widescreen.cpp).
- **Адаптеры:** [`tools/instrument_widescreen_units.py`](../tools/instrument_widescreen_units.py); [`tools/instrument_scene_units.py`](../tools/instrument_scene_units.py); [`upstream/runtime/runtime/include/at1_scene_source.hpp`](../upstream/runtime/runtime/include/at1_scene_source.hpp) :: `WorldDraw`; [`upstream/runtime/engine/include/at1/scene_stream.hpp`](../upstream/runtime/engine/include/at1/scene_stream.hpp) :: `WorkStream`.
- **Потребители:** [`upstream/runtime/runtime/src/gs/gs.cpp`](../upstream/runtime/runtime/src/gs/gs.cpp); [`upstream/runtime/runtime/src/gs/gpu/gpu.cpp`](../upstream/runtime/runtime/src/gs/gpu/gpu.cpp) :: `draw_world_geometry`; [`upstream/runtime/runtime/src/gs/gpu/hwdraw.cpp`](../upstream/runtime/runtime/src/gs/gpu/hwdraw.cpp) :: `scene_world_draw`; [`upstream/runtime/runtime/src/gs/gpu/hwdraw.wgsl`](../upstream/runtime/runtime/src/gs/gpu/hwdraw.wgsl).
- **Контракт:** [`docs/rendering/native-render-ownership.md`](rendering/native-render-ownership.md); [`docs/rendering/widescreen/native-scene-side-clip.md`](rendering/widescreen/native-scene-side-clip.md).
- **Проверки:** [`tests/rendering/geometry/test_field_camera_source.py`](../tests/rendering/geometry/test_field_camera_source.py); [`tests/rendering/geometry/test_qmap_atlas_transport.py`](../tests/rendering/geometry/test_qmap_atlas_transport.py); [`tests/rendering/geometry/test_native_geometry_contract.py`](../tests/rendering/geometry/test_native_geometry_contract.py); [`tests/rendering/geometry/test_native_actor_visibility.py`](../tests/rendering/geometry/test_native_actor_visibility.py); [`tests/test_scene_transport.py`](../tests/test_scene_transport.py); [`tests/run_qmap_apron_wgpu.py`](../tests/run_qmap_apron_wgpu.py); [`tests/run_scene_texture_seal_wgpu.py`](../tests/run_scene_texture_seal_wgpu.py).

<a id="render"></a>

### Материалы, alpha, depth и порядок рисования

- **Владельцы:** [`upstream/runtime/runtime/src/gs/gpu/hwdraw.cpp`](../upstream/runtime/runtime/src/gs/gpu/hwdraw.cpp) :: `scene_world_draw`, `scene_batch`, `WorldRenderPass`, `pipeline_for`, `prepare_scene_pipelines`; [`upstream/runtime/runtime/src/gs/gpu/hwdraw.wgsl`](../upstream/runtime/runtime/src/gs/gpu/hwdraw.wgsl); [`upstream/runtime/runtime/src/gs/gpu/scene_snapshot_batch.hpp`](../upstream/runtime/runtime/src/gs/gpu/scene_snapshot_batch.hpp); [`upstream/runtime/engine/material_pipeline.cpp`](../upstream/runtime/engine/material_pipeline.cpp); [`upstream/runtime/engine/scene_renderer.cpp`](../upstream/runtime/engine/scene_renderer.cpp) :: `SceneRenderer::compile`; [`upstream/runtime/runtime/src/gs/gpu/native_parameter_arena.hpp`](../upstream/runtime/runtime/src/gs/gpu/native_parameter_arena.hpp) :: `NativeParameterArena`; [`native/hal/src/pipeline.rs`](../native/hal/src/pipeline.rs); [`native/hal/src/commands.rs`](../native/hal/src/commands.rs) :: `RenderState`; [`native/hal/src/convert.rs`](../native/hal/src/convert.rs).
- **Адаптеры:** [`upstream/runtime/runtime/src/gs/gs.cpp`](../upstream/runtime/runtime/src/gs/gs.cpp); [`upstream/runtime/runtime/src/gs/gif.cpp`](../upstream/runtime/runtime/src/gs/gif.cpp).
- **Потребители:** [`upstream/runtime/runtime/src/gs/gpu/authored_painter.cpp`](../upstream/runtime/runtime/src/gs/gpu/authored_painter.cpp) :: `append_authored_scene`; [`upstream/runtime/runtime/src/gs/gpu/gpu.cpp`](../upstream/runtime/runtime/src/gs/gpu/gpu.cpp) :: `draw_world_geometry`, `record_scene_input`.
- **Контракт:** [`docs/rendering/native-render-ownership.md`](rendering/native-render-ownership.md); [`docs/rendering/scene/shader-startup.md`](rendering/scene/shader-startup.md).
- **Проверки:** [`tests/rendering/materials/test_world_pso_warmup.py`](../tests/rendering/materials/test_world_pso_warmup.py); [`tests/rendering/materials/test_engine_scene_material_wgpu.py`](../tests/rendering/materials/test_engine_scene_material_wgpu.py); [`tests/rendering/effects/test_surface_compositor_wgpu.py`](../tests/rendering/effects/test_surface_compositor_wgpu.py); [`tests/rendering/materials/test_native_parameter_arena.py`](../tests/rendering/materials/test_native_parameter_arena.py); [`tests/rendering/hal/run_hal_pipeline.py`](../tests/rendering/hal/run_hal_pipeline.py); [`tests/rendering/presentation/run_native_motion_prefix_wgpu.py`](../tests/rendering/presentation/run_native_motion_prefix_wgpu.py).

<a id="textures"></a>

### Текстуры, CLUT, UV, атласы и версии

- **Владельцы:** [`upstream/runtime/runtime/src/gs/gpu/native_texture_cache.hpp`](../upstream/runtime/runtime/src/gs/gpu/native_texture_cache.hpp) :: `TextureDecoder`; [`upstream/runtime/runtime/src/gs/gpu/native_texture_versions.hpp`](../upstream/runtime/runtime/src/gs/gpu/native_texture_versions.hpp) :: `Versions`; [`upstream/runtime/runtime/src/gs/gpu/native_texture_overlay.hpp`](../upstream/runtime/runtime/src/gs/gpu/native_texture_overlay.hpp); [`upstream/runtime/runtime/src/gs/gpu/sprite_texture_bounds.hpp`](../upstream/runtime/runtime/src/gs/gpu/sprite_texture_bounds.hpp) :: `Footprint`; [`upstream/runtime/runtime/src/gs/gpu/at1_hd_textures.cpp`](../upstream/runtime/runtime/src/gs/gpu/at1_hd_textures.cpp) :: `Consumer::publish_ready`; [`upstream/runtime/runtime/src/gs/gpu/hwdraw.wgsl`](../upstream/runtime/runtime/src/gs/gpu/hwdraw.wgsl); [`upstream/runtime/runtime/include/at1_tim2_transfer.hpp`](../upstream/runtime/runtime/include/at1_tim2_transfer.hpp) :: `Scope`, `Setup`.
- **Адаптеры:** [`upstream/runtime/runtime/include/at1_qmap_atlas.hpp`](../upstream/runtime/runtime/include/at1_qmap_atlas.hpp) :: `render_world`; [`upstream/runtime/runtime/src/gs/gif.cpp`](../upstream/runtime/runtime/src/gs/gif.cpp) :: `transfer_native`; [`tools/instrument_effect_asset_units.py`](../tools/instrument_effect_asset_units.py) :: `instrument_tim2_sites`.
- **Потребители:** [`upstream/runtime/runtime/src/gs/gpu/gpu.cpp`](../upstream/runtime/runtime/src/gs/gpu/gpu.cpp); [`upstream/runtime/runtime/src/gs/gpu/hwdraw.cpp`](../upstream/runtime/runtime/src/gs/gpu/hwdraw.cpp).
- **Контракт:** [`docs/content/textures/hd-textures.md`](content/textures/hd-textures.md); [`docs/rendering/widescreen/battle-atlas-sampling.md`](rendering/widescreen/battle-atlas-sampling.md).
- **Проверки:** [`tests/rendering/textures/test_native_texture_versions.py`](../tests/rendering/textures/test_native_texture_versions.py); [`tests/rendering/geometry/test_qmap_atlas_transport.py`](../tests/rendering/geometry/test_qmap_atlas_transport.py); [`tests/rendering/textures/test_native_hd_sources.py`](../tests/rendering/textures/test_native_hd_sources.py); [`tests/rendering/textures/test_native_hd_upload.py`](../tests/rendering/textures/test_native_hd_upload.py); [`tests/test_native_packet_transport.py`](../tests/test_native_packet_transport.py); [`tests/runtime/test_fmv_aot_gif.py`](../tests/runtime/test_fmv_aot_gif.py); [`tests/test_static_sprite_sampling.py`](../tests/test_static_sprite_sampling.py); [`tests/rendering/textures/test_hd_quality.py`](../tests/rendering/textures/test_hd_quality.py); [`tests/rendering/textures/test_texture_overrides.py`](../tests/rendering/textures/test_texture_overrides.py); [`tests/test_native_hd.py`](../tests/test_native_hd.py).

<a id="memory"></a>

### DMA, VRAM, alias, feedback, offscreen и readback

- **Владельцы:** [`upstream/runtime/runtime/src/gs/gpu/native_memory_bridge.hpp`](../upstream/runtime/runtime/src/gs/gpu/native_memory_bridge.hpp) :: `Bridge`; [`upstream/runtime/runtime/src/gs/gpu/source_memory.wgsl`](../upstream/runtime/runtime/src/gs/gpu/source_memory.wgsl); [`upstream/runtime/runtime/src/gs/gpu/hwdraw.cpp`](../upstream/runtime/runtime/src/gs/gpu/hwdraw.cpp) :: `export_dirty_surfaces`; [`upstream/runtime/runtime/src/gs/gpu/gpu.cpp`](../upstream/runtime/runtime/src/gs/gpu/gpu.cpp); [`upstream/runtime/runtime/include/ps2/scratch_revision.hpp`](../upstream/runtime/runtime/include/ps2/scratch_revision.hpp) :: `DeferredRanges`, `DeferredRange`; [`native/at1_native_packets.hpp`](../native/at1_native_packets.hpp) :: `OperationHeader`, `tag_boundaries`; [`native/hal/src/commands.rs`](../native/hal/src/commands.rs); [`native/hal/src/resources.rs`](../native/hal/src/resources.rs).
- **Адаптеры:** [`upstream/runtime/runtime/src/gs/gif.cpp`](../upstream/runtime/runtime/src/gs/gif.cpp) :: `transfer_native`, `transfer_deferred`, `hold_operation`; [`upstream/runtime/runtime/src/dmac.cpp`](../upstream/runtime/runtime/src/dmac.cpp) :: `deliver`, `target`; [`native/at1_deferred_enter.hpp`](../native/at1_deferred_enter.hpp) :: `reserve_source`, `complete_bank`.
- **Потребители:** [`upstream/runtime/runtime/src/gs/gpu/native_texture_cache.hpp`](../upstream/runtime/runtime/src/gs/gpu/native_texture_cache.hpp).
- **Контракт:** [`docs/rendering/scene/vram-coherence.md`](rendering/scene/vram-coherence.md); [`docs/rendering/native-render-ownership.md`](rendering/native-render-ownership.md).
- **Проверки:** [`tests/rendering/source_memory/run_wgpu_compute_order.py`](../tests/rendering/source_memory/run_wgpu_compute_order.py); [`tests/rendering/source_memory/test_native_source_memory_runtime.py`](../tests/rendering/source_memory/test_native_source_memory_runtime.py); [`tests/rendering/source_memory/test_scratch_revision.py`](../tests/rendering/source_memory/test_scratch_revision.py); [`tests/rendering/effects/test_hse_dma_write_revisions.py`](../tests/rendering/effects/test_hse_dma_write_revisions.py); [`tests/test_native_packet_transport.py`](../tests/test_native_packet_transport.py); [`tests/rendering/source_memory/test_gpu_page_cache.py`](../tests/rendering/source_memory/test_gpu_page_cache.py); [`tests/rendering/source_memory/test_vram_coherence.py`](../tests/rendering/source_memory/test_vram_coherence.py); [`tests/rendering/source_memory/test_gpu_upload_batch.py`](../tests/rendering/source_memory/test_gpu_upload_batch.py); [`tests/rendering/source_memory/test_gpu_pipeline_upload_coverage.py`](../tests/rendering/source_memory/test_gpu_pipeline_upload_coverage.py).

<a id="presentation"></a>

### FPS, stalls, очередь GPU, кадры и ACK

- **Владельцы:** [`upstream/runtime/runtime/include/at1_scene_source.hpp`](../upstream/runtime/runtime/include/at1_scene_source.hpp) :: `Frame`; [`upstream/runtime/runtime/src/gs/gs.cpp`](../upstream/runtime/runtime/src/gs/gs.cpp) :: `post_present`, `receive_source_marker`; [`upstream/runtime/runtime/src/gs/gpu/gpu.cpp`](../upstream/runtime/runtime/src/gs/gpu/gpu.cpp) :: `LiveSubmissions`, `present_scheduled_picture`, `present`; [`upstream/runtime/host/window.cpp`](../upstream/runtime/host/window.cpp) :: `service_gpu_presentation`; [`upstream/runtime/host/presentation.hpp`](../upstream/runtime/host/presentation.hpp) :: `Boundary`, `SourceAckJournal`; [`upstream/runtime/host/simulation_clock.hpp`](../upstream/runtime/host/simulation_clock.hpp); [`upstream/runtime/host/simulation_wait.hpp`](../upstream/runtime/host/simulation_wait.hpp); [`upstream/runtime/runtime/src/gs/queue.cpp`](../upstream/runtime/runtime/src/gs/queue.cpp) :: `Ring::wait_for_deadline`; [`native/hal/src/commands.rs`](../native/hal/src/commands.rs); [`native/hal/src/resources.rs`](../native/hal/src/resources.rs); [`native/hal/src/device.rs`](../native/hal/src/device.rs); [`native/hal/src/queue_timing.rs`](../native/hal/src/queue_timing.rs) :: `QueueTiming`.
- **Контракт:** [`docs/rendering/presentation/presentation-timing.md`](rendering/presentation/presentation-timing.md).
- **Проверки:** [`tests/rendering/presentation/test_gpu_present_ack.py`](../tests/rendering/presentation/test_gpu_present_ack.py); [`tests/rendering/presentation/test_native_source_presentation.py`](../tests/rendering/presentation/test_native_source_presentation.py); [`tests/rendering/presentation/run_gpu_presentation.py`](../tests/rendering/presentation/run_gpu_presentation.py); [`tests/test_host_presentation.py`](../tests/test_host_presentation.py); [`tests/rendering/source_memory/test_gpu_upload_batch.py`](../tests/rendering/source_memory/test_gpu_upload_batch.py); [`tests/rendering/presentation/test_simulation_clock.py`](../tests/rendering/presentation/test_simulation_clock.py); [`tests/test_scene_transport.py`](../tests/test_scene_transport.py); [`tests/rendering/presentation/test_compare_frame_timing.py`](../tests/rendering/presentation/test_compare_frame_timing.py); [`tests/rendering/source_memory/run_wgpu_compute_order.py`](../tests/rendering/source_memory/run_wgpu_compute_order.py).

<a id="motion"></a>

### Интерполяция движения, камера, постоянная сцена и частота вывода

- **Владельцы:** [`upstream/runtime/engine/motion_presenter.cpp`](../upstream/runtime/engine/motion_presenter.cpp) :: `MotionPresenter::try_record`; [`upstream/runtime/engine/scene_motion.cpp`](../upstream/runtime/engine/scene_motion.cpp) :: `Pair::evaluate`; [`upstream/runtime/engine/include/at1/motion_presenter.hpp`](../upstream/runtime/engine/include/at1/motion_presenter.hpp) :: `MotionScene`; [`upstream/runtime/runtime/src/gs/gpu/scene_motion_output.hpp`](../upstream/runtime/runtime/src/gs/gpu/scene_motion_output.hpp) :: `SceneMotionOutput`; [`upstream/runtime/runtime/src/gs/gpu/hwdraw.cpp`](../upstream/runtime/runtime/src/gs/gpu/hwdraw.cpp) :: `OrderedSceneFrame`, `seal_motion`, `OrderedSceneFrame::record_to`; [`upstream/runtime/runtime/src/gs/gpu/gpu.cpp`](../upstream/runtime/runtime/src/gs/gpu/gpu.cpp) :: `present_motion`; [`upstream/runtime/host/presentation.hpp`](../upstream/runtime/host/presentation.hpp) :: `SourceEdge`, `motion_window`, `SourceTurn`.
- **Адаптеры:** [`upstream/runtime/runtime/src/gs/gs.cpp`](../upstream/runtime/runtime/src/gs/gs.cpp) :: `post_present`; [`upstream/runtime/runtime/include/at1_field_camera.hpp`](../upstream/runtime/runtime/include/at1_field_camera.hpp) :: `field_camera::world_matrix`, `field_camera::publish`; [`upstream/runtime/runtime/include/at1_scene_camera.hpp`](../upstream/runtime/runtime/include/at1_scene_camera.hpp).
- **Потребители:** [`upstream/runtime/host/window.cpp`](../upstream/runtime/host/window.cpp) :: `service_gpu_presentation`.
- **Контракт:** [`docs/rendering/presentation/presentation-timing.md`](rendering/presentation/presentation-timing.md).
- **Проверки:** [`tests/rendering/presentation/test_engine_scene_motion.py`](../tests/rendering/presentation/test_engine_scene_motion.py); [`tests/rendering/presentation/test_runtime_scene_motion.py`](../tests/rendering/presentation/test_runtime_scene_motion.py); [`tests/run_qmap_apron_wgpu.py`](../tests/run_qmap_apron_wgpu.py); [`tests/rendering/geometry/test_field_camera_source.py`](../tests/rendering/geometry/test_field_camera_source.py); [`tests/rendering/geometry/test_scene_camera_math.py`](../tests/rendering/geometry/test_scene_camera_math.py); [`tests/test_host_presentation.py`](../tests/test_host_presentation.py); [`tests/input/test_pointer_spaces.py`](../tests/input/test_pointer_spaces.py); [`tests/rendering/presentation/run_native_motion_prefix_wgpu.py`](../tests/rendering/presentation/run_native_motion_prefix_wgpu.py).

<a id="models"></a>

### Модели, HiP, skinning, анимация и lifetime

- **Владельцы:** [`native/at1_scene_lists.hpp`](../native/at1_scene_lists.hpp) :: `render_models`, `project_model`; [`upstream/runtime/runtime/include/at1_hip_scene.hpp`](../upstream/runtime/runtime/include/at1_hip_scene.hpp) :: `prepare_part`, `model_state`, `submission`, `UvHistory`; [`native/at1_model_resource.hpp`](../native/at1_model_resource.hpp); [`native/at1_geometry.hpp`](../native/at1_geometry.hpp) :: `WorldResources`.
- **Адаптеры:** [`tools/instrument_widescreen_units.py`](../tools/instrument_widescreen_units.py); [`tools/instrument_model_resource_units.py`](../tools/instrument_model_resource_units.py); [`tools/instrument_authored_effect_units.py`](../tools/instrument_authored_effect_units.py) :: `hip_source_unit`.
- **Потребители:** [`upstream/runtime/runtime/src/gs/gs.cpp`](../upstream/runtime/runtime/src/gs/gs.cpp); [`upstream/runtime/runtime/src/gs/gpu/gpu.cpp`](../upstream/runtime/runtime/src/gs/gpu/gpu.cpp) :: `draw_world_geometry`; [`upstream/runtime/runtime/src/gs/gpu/hwdraw.cpp`](../upstream/runtime/runtime/src/gs/gpu/hwdraw.cpp) :: `scene_world_draw`; [`upstream/runtime/runtime/src/gs/gpu/hwdraw.wgsl`](../upstream/runtime/runtime/src/gs/gpu/hwdraw.wgsl).
- **Контракт:** [`docs/rendering/scene/model-resource-lifetime.md`](rendering/scene/model-resource-lifetime.md); [`docs/rendering/native-render-ownership.md`](rendering/native-render-ownership.md).
- **Проверки:** [`tests/rendering/geometry/test_native_model_visibility.py`](../tests/rendering/geometry/test_native_model_visibility.py); [`tests/rendering/geometry/test_model_resource.py`](../tests/rendering/geometry/test_model_resource.py); [`tests/rendering/geometry/test_model_resource_hooks.py`](../tests/rendering/geometry/test_model_resource_hooks.py); [`tests/rendering/geometry/test_model_resource_instrumentation.py`](../tests/rendering/geometry/test_model_resource_instrumentation.py); [`tests/rendering/geometry/test_model_aux_lifetime.py`](../tests/rendering/geometry/test_model_aux_lifetime.py); [`tests/rendering/geometry/test_native_geometry_contract.py`](../tests/rendering/geometry/test_native_geometry_contract.py); [`tests/run_qmap_apron_wgpu.py`](../tests/run_qmap_apron_wgpu.py).

<a id="hse"></a>

### HSE, VFX, боевые частицы, mode 5/17 и волны

- **Владельцы:** [`native/at1_scene_capture.hpp`](../native/at1_scene_capture.hpp) :: `battle_body::prepare`, `battle_body::submit`; [`native/at1_deferred_enter.hpp`](../native/at1_deferred_enter.hpp) :: `reserve_hse`, `complete_bank`; [`upstream/runtime/engine/include/at1/effect_recipe_compiler.hpp`](../upstream/runtime/engine/include/at1/effect_recipe_compiler.hpp) :: `Compiler`; [`upstream/runtime/engine/effect_wave.cpp`](../upstream/runtime/engine/effect_wave.cpp) :: `compose`; [`upstream/runtime/engine/hse_geometry.cpp`](../upstream/runtime/engine/hse_geometry.cpp); [`upstream/runtime/runtime/src/gs/battle_particle_ingress.cpp`](../upstream/runtime/runtime/src/gs/battle_particle_ingress.cpp); [`upstream/runtime/runtime/src/gs/gpu/authored_painter.cpp`](../upstream/runtime/runtime/src/gs/gpu/authored_painter.cpp) :: `append_authored_scene`.
- **Адаптеры:** [`tools/hse_effect_inventory.py`](../tools/hse_effect_inventory.py); [`tools/instrument_authored_effect_units.py`](../tools/instrument_authored_effect_units.py); [`upstream/runtime/runtime/include/at1_effect_recipe_binding.hpp`](../upstream/runtime/runtime/include/at1_effect_recipe_binding.hpp); [`native/at1_hse_source_adapter.hpp`](../native/at1_hse_source_adapter.hpp); [`native/at1_hse_dma_hooks.hpp`](../native/at1_hse_dma_hooks.hpp).
- **Потребители:** [`upstream/runtime/engine/scene_renderer.cpp`](../upstream/runtime/engine/scene_renderer.cpp); [`upstream/runtime/runtime/src/gs/gpu/hwdraw.cpp`](../upstream/runtime/runtime/src/gs/gpu/hwdraw.cpp).
- **Контракт:** [`docs/rendering/hse/effect-mode-inventory.md`](rendering/hse/effect-mode-inventory.md); [`docs/rendering/hse/ordered-pose-handoff.md`](rendering/hse/ordered-pose-handoff.md); [`docs/rendering/hse/native-plain-layers.md`](rendering/hse/native-plain-layers.md).
- **Проверки:** [`tests/rendering/effects/test_battle_hse_packets.py`](../tests/rendering/effects/test_battle_hse_packets.py); [`tests/rendering/effects/test_instrument_authored_effect.py`](../tests/rendering/effects/test_instrument_authored_effect.py); [`tests/rendering/effects/test_hse_source_signatures.py`](../tests/rendering/effects/test_hse_source_signatures.py); [`tests/rendering/effects/test_effect_recipe.py`](../tests/rendering/effects/test_effect_recipe.py); [`tests/rendering/effects/test_battle_particle_source.py`](../tests/rendering/effects/test_battle_particle_source.py); [`tests/rendering/effects/test_effect_hse_geometry.py`](../tests/rendering/effects/test_effect_hse_geometry.py); [`tests/rendering/effects/test_effect_plain_family_wgpu.py`](../tests/rendering/effects/test_effect_plain_family_wgpu.py); [`tests/rendering/effects/test_surface_compositor_wgpu.py`](../tests/rendering/effects/test_surface_compositor_wgpu.py); [`tests/run_qmap_apron_wgpu.py`](../tests/run_qmap_apron_wgpu.py).

<a id="ui"></a>

### HUD, диалог, шрифты, кириллица и UI layout

- **Владельцы:** [`native/at1_ui_text.cpp`](../native/at1_ui_text.cpp) :: `begin_dialogue`, `paint_dialogue`; [`native/at1_text_overlay.cpp`](../native/at1_text_overlay.cpp); [`native/at1_text_renderer.hpp`](../native/at1_text_renderer.hpp); [`native/at1_battle_numbers_source.hpp`](../native/at1_battle_numbers_source.hpp) :: `font_source`; [`native/at1_hud_canvas.hpp`](../native/at1_hud_canvas.hpp); [`native/at1_ui_canvas.hpp`](../native/at1_ui_canvas.hpp); [`native/at1_font_raster.cpp`](../native/at1_font_raster.cpp); [`config/ui-layout.json`](../config/ui-layout.json); [`native/at1_native_ui.hpp`](../native/at1_native_ui.hpp) :: `Ink`, `InkLayer`; [`native/at1_ui_coordinates.hpp`](../native/at1_ui_coordinates.hpp) :: `HorizontalPlacement`.
- **Адаптеры:** [`tools/ui_layout.py`](../tools/ui_layout.py); [`native/at1_deferred_enter.hpp`](../native/at1_deferred_enter.hpp) :: `reserve`, `complete_bank`.
- **Потребители:** [`upstream/runtime/runtime/src/gs/gif.cpp`](../upstream/runtime/runtime/src/gs/gif.cpp) :: `transfer_deferred`, `render_enter`; [`upstream/runtime/runtime/src/gs/gpu/at1_hud_gpu.inc`](../upstream/runtime/runtime/src/gs/gpu/at1_hud_gpu.inc); [`upstream/runtime/runtime/src/gs/gpu/window_ui.wgsl`](../upstream/runtime/runtime/src/gs/gpu/window_ui.wgsl); [`upstream/runtime/runtime/src/gs/gpu/source_memory.wgsl`](../upstream/runtime/runtime/src/gs/gpu/source_memory.wgsl).
- **Контракт:** [`docs/rendering/widescreen/native-window-hud.md`](rendering/widescreen/native-window-hud.md); [`docs/ui/ui-authoring.md`](ui/ui-authoring.md); [`docs/ui/typography/native-ui-text-consumer.md`](ui/typography/native-ui-text-consumer.md); [`docs/localization/native-russian-adapter.md`](localization/native-russian-adapter.md).
- **Проверки:** [`tests/ui/test_ui_layout.py`](../tests/ui/test_ui_layout.py); [`tests/ui/test_hud_canvas.py`](../tests/ui/test_hud_canvas.py); [`tests/ui/test_native_caption_lifetime.py`](../tests/ui/test_native_caption_lifetime.py); [`tests/test_native_ui_text.py`](../tests/test_native_ui_text.py); [`tests/ui/test_native_dialogue_ink.py`](../tests/ui/test_native_dialogue_ink.py); [`tests/ui/test_native_battle_numbers_source.py`](../tests/ui/test_native_battle_numbers_source.py); [`tests/rendering/textures/test_resident_texture_alias.py`](../tests/rendering/textures/test_resident_texture_alias.py).

<a id="portraits"></a>

### Портреты, рамки реплик и широкая апертура кат-сцен

- **Владельцы:** [`native/at1_widescreen.cpp`](../native/at1_widescreen.cpp) :: `Patch::finish_portrait`; [`native/at1_text_overlay.cpp`](../native/at1_text_overlay.cpp) :: `fit_dialogue_balloon`, `linked_portrait`; [`native/at1_dialogue_scene.hpp`](../native/at1_dialogue_scene.hpp) :: `PortraitLink`, `Ticket`; [`upstream/runtime/runtime/src/gs/gpu/hwdraw.cpp`](../upstream/runtime/runtime/src/gs/gpu/hwdraw.cpp) :: `scene_portrait_for_dialogue`, `scene_dialogue_end`, `scene_dialogue_selected`.
- **Адаптеры:** [`tools/instrument_widescreen_units.py`](../tools/instrument_widescreen_units.py); [`tools/instrument_dialogue_pointer_units.py`](../tools/instrument_dialogue_pointer_units.py); [`native/at1_hud_packets.hpp`](../native/at1_hud_packets.hpp).
- **Потребители:** [`upstream/runtime/runtime/src/gs/gpu/gpu.cpp`](../upstream/runtime/runtime/src/gs/gpu/gpu.cpp) :: `dialogue_scope`, `acknowledge_present`.
- **Контракт:** [`docs/rendering/widescreen/native-portrait-panel.md`](rendering/widescreen/native-portrait-panel.md); [`docs/ui/typography/native-ui-text-consumer.md`](ui/typography/native-ui-text-consumer.md); [`docs/testing/native-player-baseline.md`](testing/native-player-baseline.md).
- **Проверки:** [`tests/ui/test_native_portrait_aspect.py`](../tests/ui/test_native_portrait_aspect.py); [`tests/ui/test_native_portrait_panel_source.py`](../tests/ui/test_native_portrait_panel_source.py); [`tests/ui/test_native_dialogue_ink.py`](../tests/ui/test_native_dialogue_ink.py); [`tests/ui/test_native_dialogue_recovery.py`](../tests/ui/test_native_dialogue_recovery.py).

<a id="input"></a>

### Мышь, клавиатура, gamepad и выбор боевой цели

- **Владельцы:** [`upstream/runtime/host/input_dispatcher.hpp`](../upstream/runtime/host/input_dispatcher.hpp) :: `InputDispatcher`; [`native/at1_desktop_pointer.cpp`](../native/at1_desktop_pointer.cpp) :: `Coordinator::battle_observe`, `Coordinator::flush`, `Coordinator::publish_geometry`; [`native/at1_battle_pointer.cpp`](../native/at1_battle_pointer.cpp); [`native/at1_battle_pointer.hpp`](../native/at1_battle_pointer.hpp); [`upstream/runtime/host/keymap.cpp`](../upstream/runtime/host/keymap.cpp); [`upstream/runtime/host/desktop_pointer.hpp`](../upstream/runtime/host/desktop_pointer.hpp) :: `PointerBridge`; [`upstream/runtime/runtime/include/native_input_geometry.hpp`](../upstream/runtime/runtime/include/native_input_geometry.hpp) :: `PresentedGeometry`, `same_visible_ui`; [`native/at1_hud_packets.hpp`](../native/at1_hud_packets.hpp).
- **Адаптеры:** [`native/at1_scene_lists.hpp`](../native/at1_scene_lists.hpp) :: `project_actor`; [`tools/instrument_battle_pointer_units.py`](../tools/instrument_battle_pointer_units.py); [`native/at1_presented_geometry.hpp`](../native/at1_presented_geometry.hpp) :: `Ticket`, `Source`, `Roster`, `project`; [`native/at1_widescreen.cpp`](../native/at1_widescreen.cpp) :: `Patch::hud_panel_store`.
- **Потребители:** [`upstream/runtime/host/window.cpp`](../upstream/runtime/host/window.cpp); [`upstream/runtime/runtime/src/gs/gpu/hwdraw.cpp`](../upstream/runtime/runtime/src/gs/gpu/hwdraw.cpp) :: `scene_seal_texture`; [`upstream/runtime/runtime/src/gs/gpu/gpu.cpp`](../upstream/runtime/runtime/src/gs/gpu/gpu.cpp) :: `acknowledge_present`.
- **Контракт:** [`docs/input/core/native-input-events.md`](input/core/native-input-events.md); [`docs/input/core/native-pointer-ui.md`](input/core/native-pointer-ui.md); [`docs/input/battle/native-battle-pointer.md`](input/battle/native-battle-pointer.md); [`docs/input/menus/README.md`](input/menus/README.md); [`docs/input/inventory-and-shop/README.md`](input/inventory-and-shop/README.md).
- **Проверки:** [`tests/test_native_battle_target_pointer.py`](../tests/test_native_battle_target_pointer.py); [`tests/input/test_native_input_events.py`](../tests/input/test_native_input_events.py); [`tests/input/test_battle_desktop_pointer.py`](../tests/input/test_battle_desktop_pointer.py); [`tests/input/test_pointer_spaces.py`](../tests/input/test_pointer_spaces.py); [`tests/input/test_pointer_presentation_retirement.py`](../tests/input/test_pointer_presentation_retirement.py); [`tests/input/test_desktop_pointer_coordinator.py`](../tests/input/test_desktop_pointer_coordinator.py); [`tests/input/test_native_dialogue_pointer.py`](../tests/input/test_native_dialogue_pointer.py); [`tests/input/test_native_input_protocol.py`](../tests/input/test_native_input_protocol.py); [`tests/rendering/textures/test_scene_texture_seal.py`](../tests/rendering/textures/test_scene_texture_seal.py).

<a id="settings"></a>

### Запуск, настройки, DPI, язык и транзакции меню

- **Владельцы:** [`native/port_launcher.cpp`](../native/port_launcher.cpp) :: `launch_embedded`; [`native/at1_system_menu.cpp`](../native/at1_system_menu.cpp); [`native/at1_player_settings.hpp`](../native/at1_player_settings.hpp); [`upstream/runtime/host/settings.hpp`](../upstream/runtime/host/settings.hpp); [`upstream/runtime/host/content_pack_selection.hpp`](../upstream/runtime/host/content_pack_selection.hpp) :: `validate_pack_path`; [`config/launcher-defaults.ini`](../config/launcher-defaults.ini).
- **Потребители:** [`upstream/runtime/host/main.cpp`](../upstream/runtime/host/main.cpp); [`upstream/runtime/host/window.cpp`](../upstream/runtime/host/window.cpp) :: `service_system_settings`.
- **Контракт:** [`README-launcher.md`](../README-launcher.md); [`docs/ui/settings/native-pc-settings-model.md`](ui/settings/native-pc-settings-model.md); [`docs/ui/settings/native-system-menu.md`](ui/settings/native-system-menu.md).
- **Проверки:** [`tests/test_port_launcher.py`](../tests/test_port_launcher.py); [`tests/ui/test_settings_package.py`](../tests/ui/test_settings_package.py).

<a id="movies"></a>

### Ролики, титульные фоны и переходы

- **Владельцы:** [`upstream/runtime/runtime/include/at1_fmv_frame.hpp`](../upstream/runtime/runtime/include/at1_fmv_frame.hpp) :: `capture_before_submit`; [`upstream/runtime/runtime/src/gs/at1_fmv_transaction.hpp`](../upstream/runtime/runtime/src/gs/at1_fmv_transaction.hpp) :: `PreparedFrame`, `deliver`; [`upstream/runtime/runtime/include/at1_title_backdrop.hpp`](../upstream/runtime/runtime/include/at1_title_backdrop.hpp) :: `Plan`, `qualify_strips`; [`upstream/runtime/runtime/src/gs/gs.cpp`](../upstream/runtime/runtime/src/gs/gs.cpp) :: `render_title`, `retire_title_sprite`, `render_fmv`, `retire_fmv_strip`; [`upstream/runtime/runtime/src/gs/gpu/gpu.cpp`](../upstream/runtime/runtime/src/gs/gpu/gpu.cpp) :: `TitleBackdrop`.
- **Адаптеры:** [`tools/instrument_fmv_units.py`](../tools/instrument_fmv_units.py); [`tools/instrument_menu_keyboard_units.py`](../tools/instrument_menu_keyboard_units.py); [`native/at1_title_source.hpp`](../native/at1_title_source.hpp).
- **Потребители:** [`upstream/runtime/runtime/src/gs/gif.cpp`](../upstream/runtime/runtime/src/gs/gif.cpp); [`upstream/runtime/runtime/src/gs/gpu/hwdraw.cpp`](../upstream/runtime/runtime/src/gs/gpu/hwdraw.cpp).
- **Контракт:** [`docs/rendering/presentation/native-movie-streaming.md`](rendering/presentation/native-movie-streaming.md); [`docs/rendering/scene/native-title-backdrop.md`](rendering/scene/native-title-backdrop.md); [`docs/runtime/native-new-game-transition.md`](runtime/native-new-game-transition.md).
- **Проверки:** [`tests/runtime/test_fmv_aot_gif.py`](../tests/runtime/test_fmv_aot_gif.py); [`tests/rendering/presentation/test_native_film_holds_wgpu.py`](../tests/rendering/presentation/test_native_film_holds_wgpu.py); [`tests/test_title_backdrop.py`](../tests/test_title_backdrop.py); [`tests/test_new_game_pair_order.py`](../tests/test_new_game_pair_order.py).

<a id="runtime"></a>

### EE/VU0, AOT, RAM, guest scheduling и сохранения

- **Владельцы:** [`upstream/runtime/runtime/src/dispatch.cpp`](../upstream/runtime/runtime/src/dispatch.cpp) :: `dispatch`; [`upstream/runtime/runtime/src/system.cpp`](../upstream/runtime/runtime/src/system.cpp); [`upstream/runtime/runtime/src/vu_micro.cpp`](../upstream/runtime/runtime/src/vu_micro.cpp); [`upstream/runtime/runtime/src/vif.cpp`](../upstream/runtime/runtime/src/vif.cpp); [`native/at1_native_memory.cpp`](../native/at1_native_memory.cpp); [`upstream/runtime/recomp/`](../upstream/runtime/recomp/); [`upstream/runtime/runtime/include/ps2/memory.hpp`](../upstream/runtime/runtime/include/ps2/memory.hpp) :: `copy_to_ram`, `fill_ram`, `store_ram`; [`upstream/runtime/runtime/include/ps2/ram_address.hpp`](../upstream/runtime/runtime/include/ps2/ram_address.hpp) :: `physical`, `offset`; [`upstream/runtime/runtime/include/scene_registry_revision.hpp`](../upstream/runtime/runtime/include/scene_registry_revision.hpp) :: `written`; [`upstream/runtime/runtime/include/source_memory_revision.hpp`](../upstream/runtime/runtime/include/source_memory_revision.hpp) :: `CachedCheck`, `replace_ram`; [`upstream/runtime/runtime/src/memory.cpp`](../upstream/runtime/runtime/src/memory.cpp).
- **Адаптеры:** [`tools/build_windows.py`](../tools/build_windows.py) :: `NATIVE_TRANSFORMS`.
- **Потребители:** [`upstream/runtime/runtime/src/gs/gif.cpp`](../upstream/runtime/runtime/src/gs/gif.cpp); [`upstream/runtime/host/main.cpp`](../upstream/runtime/host/main.cpp).
- **Контракт:** [`docs/build/native-only-pipeline.md`](build/native-only-pipeline.md); [`docs/runtime/native-iop-memory.md`](runtime/native-iop-memory.md).
- **Проверки:** [`tests/runtime/test_native_vif1_source.py`](../tests/runtime/test_native_vif1_source.py); [`tests/runtime/test_vu_code_page_dirty.py`](../tests/runtime/test_vu_code_page_dirty.py); [`tests/runtime/test_vu_q_branch_index.py`](../tests/runtime/test_vu_q_branch_index.py); [`tests/runtime/test_vu_branch_history.py`](../tests/runtime/test_vu_branch_history.py); [`tests/runtime/test_static_dispatch.py`](../tests/runtime/test_static_dispatch.py); [`tests/runtime/test_native_state_layout.py`](../tests/runtime/test_native_state_layout.py); [`tests/test_instrumentation_composition.py`](../tests/test_instrumentation_composition.py); [`tests/runtime/test_bulk_write_sources.py`](../tests/runtime/test_bulk_write_sources.py); [`tests/runtime/test_iop_read_publication.py`](../tests/runtime/test_iop_read_publication.py); [`tests/ui/test_native_label_lifecycle.py`](../tests/ui/test_native_label_lifecycle.py); [`tests/runtime/test_ee_hotload.py`](../tests/runtime/test_ee_hotload.py).

<a id="resources"></a>

### Архивы, компоненты, ресурсы и загрузка

- **Владельцы:** [`native/at1_native_resources.cpp`](../native/at1_native_resources.cpp) :: `Session::prepare`, `Session::finish`; [`native/at1_resource_provider.hpp`](../native/at1_resource_provider.hpp); [`native/at1_resource_package.cpp`](../native/at1_resource_package.cpp); [`native/at1_resource_file.cpp`](../native/at1_resource_file.cpp); [`upstream/runtime/runtime/src/disc.cpp`](../upstream/runtime/runtime/src/disc.cpp) :: `read_native_file`; [`upstream/runtime/host/game_data_boot.hpp`](../upstream/runtime/host/game_data_boot.hpp).
- **Адаптеры:** [`tools/instrument_resource_units.py`](../tools/instrument_resource_units.py); [`native/at1_fastboot.cpp`](../native/at1_fastboot.cpp).
- **Потребители:** [`upstream/runtime/host/main.cpp`](../upstream/runtime/host/main.cpp); [`upstream/runtime/runtime/src/iop/cdvd.cpp`](../upstream/runtime/runtime/src/iop/cdvd.cpp); [`upstream/runtime/runtime/src/iop/cdvdfsv.cpp`](../upstream/runtime/runtime/src/iop/cdvdfsv.cpp).
- **Контракт:** [`docs/content/resources/component-data-format.md`](content/resources/component-data-format.md); [`docs/runtime/native-file-io.md`](runtime/native-file-io.md); [`docs/runtime/performance-and-fastboot.md`](runtime/performance-and-fastboot.md).
- **Проверки:** [`tests/test_native_resources.py`](../tests/test_native_resources.py); [`tests/test_component_disc_reader.py`](../tests/test_component_disc_reader.py); [`tests/resources/test_native_disc_transfer.py`](../tests/resources/test_native_disc_transfer.py); [`tests/runtime/test_iop_read_publication.py`](../tests/runtime/test_iop_read_publication.py); [`tests/resources/test_fastboot_instrumentation.py`](../tests/resources/test_fastboot_instrumentation.py); [`tests/resources/test_resource_package_boundary.py`](../tests/resources/test_resource_package_boundary.py); [`tests/resources/test_resource_archive_hook_count.py`](../tests/resources/test_resource_archive_hook_count.py).

<a id="audio"></a>

### Музыка, звук, ADX, loop и SPU2 (живой владелец)

- **Владельцы:** [`native/at1_audio_adx.inc`](../native/at1_audio_adx.inc) :: `decode_adx_stereo_block`; [`native/at1_audio_replacement.inc`](../native/at1_audio_replacement.inc) :: `replacement_observe`; [`upstream/runtime/runtime/src/iop/native_lossless_game.cpp`](../upstream/runtime/runtime/src/iop/native_lossless_game.cpp) :: `configure_game_lossless`; [`upstream/runtime/runtime/src/iop/spu2.cpp`](../upstream/runtime/runtime/src/iop/spu2.cpp) :: `render_voice`; [`upstream/runtime/host/stretch.cpp`](../upstream/runtime/host/stretch.cpp).
- **Адаптеры:** [`tools/instrument_audio_units.py`](../tools/instrument_audio_units.py).
- **Потребители:** [`upstream/runtime/host/window.cpp`](../upstream/runtime/host/window.cpp).
- **Контракт:** [`docs/audio/README.md`](audio/README.md).
- **Проверки:** [`tests/audio/test_audio_cpu.py`](../tests/audio/test_audio_cpu.py); [`tests/audio/test_audio_direct_output.py`](../tests/audio/test_audio_direct_output.py); [`tests/audio/test_native_music_real_loop_pipeline.py`](../tests/audio/test_native_music_real_loop_pipeline.py); [`tests/audio/test_audio_adx_module.py`](../tests/audio/test_audio_adx_module.py); [`tests/audio/test_audio_codec_boundary.py`](../tests/audio/test_audio_codec_boundary.py).

<a id="build"></a>

### Build, SOURCE, PLAYER, hooks, mirrors

- **Владельцы:** [`tools/build_local_translator.py`](../tools/build_local_translator.py); [`tools/build_wgpu_hal.py`](../tools/build_wgpu_hal.py); [`native/hal`](../native/hal); [`upstream/runtime/cmake/hal.cmake`](../upstream/runtime/cmake/hal.cmake); [`native/hal/include/at1/hal.h`](../native/hal/include/at1/hal.h); [`tools/build_windows.py`](../tools/build_windows.py) :: `NATIVE_TRANSFORMS`, `native_profile_sources`, `validate_native_sources`; [`tools/native_sources.py`](../tools/native_sources.py) :: `tracked_mirrors`; [`tools/package_port.py`](../tools/package_port.py); [`tools/ci_windows_runtime.py`](../tools/ci_windows_runtime.py); [`upstream/runtime/CMakeLists.txt`](../upstream/runtime/CMakeLists.txt).
- **Контракт:** [`SOURCE-BUILD.md`](../SOURCE-BUILD.md); [`docs/build/portable-package.md`](build/portable-package.md); [`docs/build/windows-runtime-ci.md`](build/windows-runtime-ci.md); [`docs/testing/portable-validation.md`](testing/portable-validation.md).
- **Проверки:** [`tests/run_portable.py`](../tests/run_portable.py); [`tests/test_package_port.py`](../tests/test_package_port.py); [`tests/build_tools/test_source_tree_binding.py`](../tests/build_tools/test_source_tree_binding.py); [`tests/test_instrumentation_composition.py`](../tests/test_instrumentation_composition.py); [`tests/hal_test_support.py`](../tests/hal_test_support.py).

## Размещение исходников

- `native/` — адаптеры и нативные подсистемы игры.
- `upstream/runtime/host/` — окно, ввод, настройки, часы и вывод; `upstream/runtime/engine/` — сцена и материалы.
- `upstream/runtime/runtime/` — исполнение исходной логики, транспорт данных и GPU-потребители.
- `tools/` — сборка, преобразования AOT и импорт ресурсов; `tests/` — проверки и эталонные реализации.
