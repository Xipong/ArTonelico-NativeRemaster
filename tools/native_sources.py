#!/usr/bin/env python3
"""Canonical source ownership and receipt inventories for the native PC player.

Project adapters compile directly; runtime-owned sources remain in runtime.
Former duplicate paths are rejected rather than populated.
"""
from __future__ import annotations

import argparse
from functools import cache
from pathlib import Path
import sys
from types import ModuleType


def native(*names):
    return tuple('native/' + name for name in names)


DESKTOP_SOURCES = native(
    'at1_ui_coordinates.hpp',
    *(f'at1_{name}.{ext}' for name in (
        'pointer', 'pointer_runtime', 'crafting_pointer', 'dialogue_pointer', 'recipe_pointer',
        'items_pointer', 'items_categories', 'confirmation', 'items_target',
    ) for ext in ('hpp', 'cpp')),
    *('input/desktop/' + name for name in (
        'coordinator.hpp', 'action_helpers.hpp', 'actions.cpp', 'battle.cpp', 'extras.cpp',
        'field.cpp', 'inventory.cpp', 'lifecycle.cpp', 'menus.cpp', 'presentation.cpp',
    )),
    'at1_presented_geometry.hpp',
    'at1_source_ui.hpp', 'at1_ui_owner.hpp', 'at1_source_menu_registry.hpp', 'at1_menu_keyboard_sites.inc',
    'at1_source_title_session.hpp', 'at1_title_source.hpp', 'at1_interaction_environment.hpp',
    'at1_guest_source_ram.hpp',
    'at1_source_item_list.hpp', 'at1_list_pointer.hpp', 'at1_list_records.hpp',
    'at1_extra_source.hpp', 'at1_source_media.hpp', 'at1_field_pointer.hpp',
    'at1_field_grid.hpp', 'at1_field_collision.hpp', 'at1_field_floor_picker.hpp',
    'at1_shop_pointer.hpp', 'at1_shop_pointer.cpp',
)

BATTLE_NATIVE_SOURCES = native('at1_battle_pointer.hpp', 'at1_battle_pointer.cpp')

TEXT_NATIVE_SOURCES = native('at1_retail_elf.hpp', 'at1_text_bootstrap.hpp', 'at1_text_bootstrap.cpp', 'at1_text_overlay.hpp',
                 'at1_text_overlay.cpp', 'at1_text_flow.hpp', 'at1_dialogue_review.hpp')

UI_TEXT_NATIVE_SOURCES = native(
    'at1_ui_text.hpp', 'at1_ui_text.cpp', 'at1_database.hpp',
    'ui/text/catalog.cpp', 'ui/text/source.cpp', 'ui/text/composed.cpp',
    'ui/text/flow.cpp', 'ui/text/labels.cpp', 'ui/text/font.cpp',
    'ui/text/dialogue.cpp', 'ui/text/state.cpp',
    'ui/text/internal.hpp', 'ui/text/labels.hpp', 'ui/text/help_art.hpp',
)

RU_NATIVE_SOURCES = native(
    'at1_text_source.hpp', 'at1_text_heap.hpp', 'at1_font_raster.hpp', 'at1_font_raster.cpp', 'at1_text_renderer.hpp',
    'at1_help_layout.hpp', 'at1_story_controls.hpp', 'at1_story_controls.cpp',
    'at1_input_prompts.hpp', 'at1_input_prompts.cpp', 'at1_text_layout.hpp',
)
RU_NATIVE_SOURCES += UI_TEXT_NATIVE_SOURCES

SYSTEM_NATIVE_SOURCES = native(
    'at1_system_menu.hpp', 'at1_system_menu.cpp', 'at1_native_ui.hpp', 'at1_text_renderer.hpp', 'at1_ui_coordinates.hpp',
    'at1_window_ui.hpp', 'at1_encounter_hud_carry.hpp', 'at1_pc_settings_model.hpp', 'at1_settings_types.hpp',
    'at1_source_menu_registry.hpp', 'at1_ui_owner.hpp', 'at1_field_offer.hpp',
    'at1_battle_numbers_source.hpp', 'at1_dialogue_scene.hpp', 'at1_dialogue_anchor_intent.hpp',
)

UI_INSTRUMENTATION_SOURCES = tuple(dict.fromkeys((
    *native('at1_input_prompts.cpp', 'at1_input_prompts.hpp', 'at1_text_layout.hpp', 'at1_help_layout.hpp'),
    *UI_TEXT_NATIVE_SOURCES, *SYSTEM_NATIVE_SOURCES,
)))
NAME_NATIVE_SOURCES = native('at1_name_text.hpp', 'at1_name_text.cpp')

_TEXTURE_LABEL_LOCAL = native(
    'at1_texture_labels.hpp', 'at1_texture_labels.cpp', 'at1_ui_coordinates.hpp',
    'at1_ui_layout_data.hpp',
    'at1_battle_names.hpp', 'at1_pc_caption_font.hpp', 'at1_battle_commands.hpp', 'at1_map_captions.hpp',
    'at1_caption_image.hpp', 'at1_result_captions.hpp', 'at1_enemy_name_captions.hpp', 'at1_item_sheet.hpp',
    'at1_caption_outline.hpp', 'stb_truetype.h',
    'at1_hud_source.hpp', 'at1_presented_geometry.hpp',
)

# These files also belong to the runtime source manifest. A detached runtime
# checkout must match the corresponding project paths byte for byte.
RUNTIME_PREFIX = 'upstream/runtime/'
PROGRAM_BANK_TOOL = RUNTIME_PREFIX + 'core/tools/tkte_banks.py'
MEDIA_TOOL = RUNTIME_PREFIX + 'core/tools/tkte_media.py'
DISPATCH_TOOL = RUNTIME_PREFIX + 'core/tools/tkte_dispatch.py'
VULKAN_TOOL = RUNTIME_PREFIX + 'core/tools/tkte_vulkan.py'
PROGRAM_BANK_READER = RUNTIME_PREFIX + 'core/runtime/include/ps2/program_banks.hpp'
HD_RUNTIME = (
    *('runtime/src/render/gpu/' + name for name in (
        'at1_hd_textures.hpp', 'at1_hd_textures.cpp', 'display/source.cpp', 'display/source.hpp',
        'display/state.hpp', 'display/caption_arena.hpp')),
    *('core/runtime/src/render/gpu/' + name for name in (
        'at1_hd_xxhash.h', 'at1_dds_file.hpp', 'at1_dds.hpp',
        'pcsx2_replacement_key.hpp', 'replacement_stream.hpp',
        'replacement_name.hpp', 'replacement_worker.hpp', 'replacement_digest.hpp',
        'texture_region.hpp', 'replacement_intake.hpp', 'replacement_residency.hpp',
        'native_image_binding.hpp', 'native_image_resources.hpp')),
    'core/runtime/src/render/at1_asset_input.hpp',
    *('core/engine/vulkan/shaders/' + name for name in (
        'raster_sampling.glsl', 'decoded_texture.glsl', 'indexed_sprite_cell.glsl', 'texture_address.glsl')),
)
HD_NATIVE_SOURCES = tuple(RUNTIME_PREFIX + name for name in HD_RUNTIME)
_TEXTURE_LABEL_RUNTIME = (
    'core/runtime/include/ps2/file_bytes.hpp',
    'core/runtime/include/ps2/font_raster.hpp',
    'core/runtime/include/ps2/gs_image_transfer.hpp', 'core/runtime/include/ps2/texture_atlas.hpp',
    'core/runtime/include/ps2/utf8.hpp', 'core/runtime/include/ps2/gs_types.hpp',
    'core/runtime/include/at1_image_data.hpp', 'core/runtime/include/ps2/image_source.hpp',
    'core/runtime/include/at1_sha256.hpp', 'core/runtime/include/ps2/camera_projection.hpp',
    'core/runtime/include/ps2/ui_coordinates.hpp', 'core/runtime/include/ps2/hud_layout.hpp',
)
TEXTURE_LABEL_NATIVE_SOURCES = _TEXTURE_LABEL_LOCAL + tuple(RUNTIME_PREFIX + name for name in _TEXTURE_LABEL_RUNTIME)
RUNTIME_MODULES = (PROGRAM_BANK_READER.removeprefix(RUNTIME_PREFIX), PROGRAM_BANK_TOOL.removeprefix(RUNTIME_PREFIX),
                    MEDIA_TOOL.removeprefix(RUNTIME_PREFIX), DISPATCH_TOOL.removeprefix(RUNTIME_PREFIX),
                    VULKAN_TOOL.removeprefix(RUNTIME_PREFIX),
                    'core/runtime/include/ps2/range_reader.hpp', 'core/runtime/include/ps2/replay_cache.hpp',
                    'core/tools/tkte_optimization.py', 'core/host/pad_port.hpp',
                    'core/runtime/include/ps2/pad_presses.hpp',
                    'core/host/input/analog.hpp', 'core/host/native_input_coordinates.hpp',
                    'core/host/controller_motion.hpp', 'core/host/wsl_code_prewarm.hpp',
                    'core/runtime/src/ee/program_memory.hpp', 'core/runtime/src/at1_io_tail.hpp',
                    'core/host/at1_ee_cpu_trace.hpp', 'core/host/input/pointer_queue.hpp',
                    'core/host/input/scene_publication.hpp', 'core/runtime/include/native_input_geometry.hpp',
                    'core/runtime/include/at1_source_ram_view.hpp', 'core/runtime/include/at1_display_resources.hpp',
                    'core/runtime/include/at1_surface_resources.hpp',
                    *('core/engine/' + name for name in (
                        'scene_renderer.cpp', 'vulkan_effect.cpp', 'effect_wave.cpp', 'hse_geometry.cpp')),
                    *('core/engine/include/at1/' + name for name in (
                        'effect_author.hpp', 'effect_visual_state.hpp', 'effect_wave.hpp', 'hse_geometry.hpp',
                        'hse_source.hpp', 'scene_renderer.hpp', 'scene_transport.hpp', 'textured_effect_source.hpp',
                        'vulkan_effect.hpp', 'vulkan_hse.hpp', 'vulkan_wave.hpp')),
                    *('core/runtime/include/ps2/' + name for name in (
                        'lzr.hpp', 'tim2.hpp', 'presentation_exchange.hpp', 'presented_history.hpp',
                        'pointer_command.hpp', 'latest_value.hpp', 'scene_journal.inl', 'scene_journal_impl.inl')),
                    *('core/runtime/include/ps2/' + name for name in (
                        'archive_lookahead.hpp', 'archive_residency.hpp', 'installed_file_source.hpp',
                        'ordered_admission.hpp', 'relative_file_win32.hpp', 'deferred_order.hpp',
                        'world_vertex_view.hpp', 'world_normal_prefix.hpp', 'world_geometry.hpp', 'independent_uv.hpp')),
                    *('core/runtime/src/render/gpu/' + name for name in (
                        'capture_completion.hpp', 'present_capture.hpp', 'texture_coverage.hpp', 'scene_bank_copy.hpp',
                        'sprite_texture_bounds.hpp', 'additive_ribbon.hpp', 'world_mesh_packing.hpp')),
                    'core/runtime/src/async_raster_spool.hpp', 'core/runtime/src/render/ordered_pages.hpp',
                    'core/runtime/include/ps2/text_flow.hpp', 'core/runtime/include/ps2/text_flow_ru.hpp',
                    'core/runtime/include/ps2/font_gdi.hpp',
                    'core/runtime/include/ps2/named_text.hpp', 'core/runtime/include/ps2/localization.hpp',
                    *_TEXTURE_LABEL_RUNTIME, *HD_RUNTIME, 'core/runtime/include/ps2/crc32.hpp',
                    'core/runtime/include/ps2/video_geometry.hpp', 'core/runtime/include/ps2/window_target.hpp',
                    'core/runtime/include/ps2/scripted_input.hpp', 'core/runtime/include/ps2/capture_tiles.hpp',
                    'core/cmake/desktop.cmake', 'core/host/window/display_mode.hpp',
                    'core/host/window/display_transaction.hpp', 'core/host/input/key_snapshot.hpp',
                    'core/host/input/binding_edits.hpp', 'core/host/input/pad_events.hpp',
                    'core/host/window/controller_input.hpp', 'core/host/window/desktop_session.hpp',
                    'core/host/window/notification_text.hpp', 'core/host/window/pad_queue_test.hpp',
                    'core/runtime/include/ps2/indirect_readback.hpp', 'core/runtime/include/ps2/scene_retirement.hpp',
                    'core/runtime/include/ps2/atomic_file.hpp', 'core/runtime/include/ps2/vif_transfer.hpp',
                    'core/runtime/src/ee/events.hpp', 'core/runtime/src/ee/execution.inl',
                    'core/runtime/src/vif.hpp', 'core/runtime/src/ee/vif_port.inl',
                    'core/runtime/include/ps2/cop2.hpp', 'core/runtime/src/ee/vu0_micro.cpp',
                    'core/runtime/src/ee/checkpoint.inl', 'core/runtime/src/replay_input.hpp',
                    'core/runtime/src/quick_playback.inl', 'core/runtime/src/quick_replay.inl',
                    'core/engine/include/at1/model_vertex.hpp', 'core/engine/include/at1/vulkan_attachment_copy.hpp',
                    *('core/runtime/include/ps2/' + name for name in (
                        'clip_transform.hpp', 'effect_projection.hpp', 'gif_tag.hpp', 'native_raster_state.hpp',
                        'primitive_topology.hpp', 'source_material_program.hpp',
                        'published_lease.hpp', 'scene_aperture.hpp', 'vertex_channels.hpp', 'visual_camera.hpp',
                        'visual_order.hpp', 'vu_matrix.hpp', 'vu_visibility.hpp',
                    )),
                    'core/runtime/include/ps2/machine.hpp',
                    'core/host/runner/session.hpp', 'core/host/input/key_layout.hpp', 'core/host/input/pad_layout.hpp',
                    'core/host/input/client_viewport.hpp', 'core/host/input/shortcuts.hpp',
                    'core/host/window/control_state.hpp', 'core/host/window/controls.hpp',
                    'core/host/window/input_cycle.inl', 'core/host/window/key_card.inl',
                    'core/host/window/notification_panel.hpp',
                    'core/runtime/src/ee/vu1.hpp', 'core/runtime/src/ee/vu_memory.hpp',
                    'core/runtime/src/ee/graphics_registers.hpp',
                    'core/runtime/src/ee/lifecycle.inl', 'core/runtime/src/ee/presentation.inl',
                    'core/runtime/src/async_replay_record.hpp', 'core/runtime/src/replay_digest.hpp',
                    'core/runtime/src/replay_journal.hpp', 'core/runtime/src/payload_spool.hpp',
                    'core/runtime/include/ps2/at1_tail_trace.hpp',
                    'core/host/window/scheduled.inl', 'core/runtime/include/ps2/scene_presentation.hpp',
                    'core/runtime/src/render/ring_deadline.inl',
                    'core/runtime/src/render/queue_stats.hpp',
                    'core/runtime/src/render/ring_wait.inl', 'core/runtime/src/render/queue_wait.hpp',
                    *('core/runtime/src/render/gpu/' + name for name in (
                        'display_device.hpp', 'surface_compositor.hpp', 'surface_control.hpp',
                        'surface_frame.hpp', 'surface_programs.hpp', 'surface_resize.hpp',
                        'submission_worker.hpp', 'scene_buffers.hpp', 'scene_depth.hpp', 'scene_history.hpp',
                        'scene_images.hpp', 'scene_prefix_cache.hpp', 'scene_storage.hpp',
                        'submission_queue.hpp', 'raster_compiler.hpp', 'resource_pool.hpp',
                        'prepared_vertex_cache.hpp', 'descriptor_cache.hpp',
                        'surface_worker.hpp', 'visual_scene_output.hpp',
                        'native_alpha_support.hpp', 'native_depth_sync.hpp', 'native_image_views.hpp',
                        'native_atlas_apron.hpp', 'native_atlas_cache.hpp', 'native_atlas_pixels.hpp',
                        'native_atlas_registration.hpp',
                        'native_capture_readback.hpp', 'native_readback.hpp', 'checkpoint_planes.hpp',
                        'native_pc_material.hpp', 'native_raster_shape.hpp', 'native_surface_resample.hpp',
                        'native_rgb_binding.hpp', 'native_texture_cache.hpp', 'native_texture_opacity.hpp',
                        'native_texture_program.hpp', 'scene_snapshot_batch.hpp',
                        'native_parameter_cache.hpp', 'native_recording_upload.hpp',
                        'native_resident_geometry.hpp', 'raster_projection.hpp', 'screen_bounds.hpp',
                    )),
                    'core/host/window/presentation.inl', 'core/host/window/run.inl', 'core/host/window/final_frame.hpp',
                    'runtime/include/at1_authored_hud.hpp', 'runtime/include/at1_battle_hud.hpp',
                    'runtime/include/at1_caption_geometry.hpp', 'runtime/include/at1_encounter_gauge.hpp',
                    'runtime/include/at1_encounter_hud.hpp', 'runtime/include/at1_encounter_hud_assets.hpp')

SCENE_CAMERA_HEADERS = tuple(f'runtime/include/at1_{name}.hpp' for name in (
    'qmap_atlas', 'qmap_material', 'qmap_records', 'room_qmap', 'room_visibility',
    'display_source', 'native_capture_source', 'backdrop_source', 'ui_texture_source', 'glyph_cache',
    'field_camera', 'world_memory', 'scene_source', 'screen_source', 'effect_geometry', 'effect_camera',
    'strip_math', 'ui_screen', 'ui_leaf_source', 'projected_source', 'projected_strip',
    'texture_construction_source', 'screen_record_source', 'ribbon_source', 'callback_screen_source',
    'geometry_record_source', 'animated_strip_source', 'mesh_source', 'surface_source',
    'surface_geometry_source', 'effect_surface_source', 'capture_source', 'effect_graph_cut',
    'graphics_boot_source', 'graphics_sdk_source', 'frame_finish_source', 'game_cadence',
    'resource_lifecycle_source', 'font_source', 'primitive_source', 'screen_material_source',
    'scene_camera', 'model_collection', 'model_transform', 'hip_scene',
    'hip_game_pose', 'dynamic_blend', 'hip_textures',
))
AUDIO_PROJECT_ADAPTERS = (
    'at1_native_music.hpp', 'at1_native_music.cpp', 'at1_audio_contract.hpp',
    'at1_audio_trace.hpp', 'at1_audio_guest_read.inc',
    'at1_audio_trace.inc', 'at1_adx_decoder.cpp', 'at1_mono_audio.hpp',
)

SLICE_NATIVE_SOURCES = native(
    'at1_native_resources.hpp', 'at1_native_resources.cpp', 'at1_native_lzr.hpp',
    'at1_native_lzr.cpp', 'at1_native_strings.hpp', 'at1_native_strings.cpp',
    'at1_leaf_wallet.hpp', 'at1_campaign_source.hpp',
    'at1_native_memory.hpp', 'at1_native_memory.cpp', *AUDIO_PROJECT_ADAPTERS,
    'at1_native_controller.hpp', 'at1_native_controller.cpp',
    'at1_card_service.hpp', 'at1_card_service.cpp',
    'at1_movie_file.hpp', 'at1_movie_file.cpp', 'at1_movie_read_source.hpp',
    'at1_field_grid.hpp', 'at1_field_collision.hpp', 'at1_field_collision_source.hpp', 'at1_field_support.hpp',
    'at1_room_objects.hpp', 'at1_room_objects_source.hpp', 'at1_room_volume_index.hpp', 'at1_room_geometry.hpp',
    'at1_room_tick.hpp', 'at1_room_tick_source.hpp',
    'at1_field_movement.hpp', 'at1_field_movement_source.hpp', 'at1_field_volumes.hpp',
    'at1_resource_manifest.hpp', 'at1_event_script.hpp', 'at1_event_script.cpp', 'at1_event_executor.cpp', 'at1_event_state.hpp',
    'at1_archive_io.hpp', 'at1_archive_io.cpp',
    'at1_resource_identity.hpp', 'at1_resource_package.hpp',
    'at1_resource_package.cpp', 'at1_resource_file.hpp', 'at1_resource_file.cpp', 'at1_event_vm.hpp',
    'at1_scene_registry.hpp', 'at1_scene_capture.hpp', 'at1_native_capture.hpp', 'at1_backdrop_layout.hpp',
    'at1_hse_timeline.hpp', 'at1_actor_projection.hpp',
    'at1_field_interaction.hpp',
    'at1_battle_targets.hpp', 'at1_battle_targets_source.hpp',
    'at1_battle_initiative.hpp', 'at1_battle_initiative_source.hpp',
    'at1_battle_admission.hpp', 'at1_battle_admission_source.hpp',
)

IOP_KERNEL_SOURCES = (
    'core/runtime/src/iop/kernel.cpp', 'core/runtime/src/iop/kernel.hpp',
    'core/runtime/src/iop/iop.hpp', 'core/runtime/src/iop/kernel_events.hpp',
    'core/runtime/src/iop/cpu_probes.hpp', 'core/runtime/src/iop/cpu.cpp',
    'core/runtime/src/iop/libs.cpp', 'core/runtime/include/ps2/sio2_ports.hpp',
)
INSTALLED_DISC_SOURCES = (
    'core/runtime/include/ps2/disc_access.hpp', 'core/runtime/include/ps2/installed_disc.hpp',
    'core/runtime/include/ps2/installed_root.hpp', 'core/runtime/include/ps2/installed_components.hpp',
    'core/runtime/include/ps2/installed_catalog.hpp', 'core/runtime/include/ps2/native_file.hpp',
    'core/runtime/include/ps2/positioned_file.hpp',
    'core/runtime/src/disc/boot_config.hpp',
    'core/runtime/src/disc/installed.inl', 'core/runtime/src/disc/transfer.hpp',
)
DISC_READ_RUNTIME_ADAPTERS = (
    *INSTALLED_DISC_SOURCES,
    'runtime/include/ps2/disc.hpp', 'runtime/src/disc.cpp',
    'core/runtime/src/iop/cdvd.cpp', 'core/runtime/src/iop/cdvdfsv.cpp', 'core/runtime/src/iop/io.hpp',
    *IOP_KERNEL_SOURCES, 'runtime/include/ps2/state.hpp',
    'core/runtime/src/iop/cdvd.hpp', 'core/runtime/src/iop/cdvd_installed.hpp',
    'runtime/src/iop/cdvd_media.hpp', 'runtime/src/iop/io_media.hpp',
    'core/runtime/src/iop/cdvd_read_ahead.hpp', 'core/runtime/src/iop/file_cursor.hpp',
    'core/runtime/src/iop/io.cpp',
    'core/runtime/src/iop/read_publication.hpp', 'core/runtime/src/iop/cpu_memory.hpp',
    'core/runtime/include/ps2/iop_event_queue.hpp', 'core/runtime/include/ps2/state_stream.hpp',
)

AUDIO_RUNTIME_ADAPTERS = (*INSTALLED_DISC_SOURCES, 'runtime/include/ps2/disc.hpp', 'runtime/include/ps2/native_lossless_game.hpp',
                          'core/runtime/include/ps2/afs.hpp', 'core/runtime/include/ps2/retained_bank.hpp',
                          'core/runtime/include/ps2/audio_clip_work.hpp',
                          'runtime/src/iop/at1_mono_audio.cpp', 'core/runtime/src/iop/native_adx.cpp',
                          'core/runtime/include/ps2/native_adx.hpp', 'core/runtime/include/ps2/audio_source_work.hpp',
                          'core/runtime/include/ps2/replay_cache.hpp',
                          'core/runtime/include/ps2/native_stereo_stream.hpp', 'runtime/src/iop/native_lossless_game.cpp',
                          'runtime/include/at1_sequence_source.hpp', 'core/runtime/src/iop/voice_dsp.hpp',
                          'runtime/src/iop/at1_ezmidi_bank.cpp', 'runtime/src/iop/at1_ezmidi_bank.hpp',
                          'runtime/src/iop/at1_ezmidi_bytes.hpp',
                          'runtime/src/iop/at1_ezmidi_sequence.hpp', 'runtime/src/iop/at1_sequence_catalog.hpp',
                          'runtime/src/iop/at1_sequence_assets.hpp', 'core/runtime/include/ps2/audio_sequence.hpp',
                          'runtime/src/iop/at1_sequence_playback.hpp',
                          'runtime/src/iop/at1_sequence_player.cpp', 'runtime/src/iop/at1_sequence_player.hpp',
                          'runtime/src/iop/at1_sequence_source.cpp',
                          'runtime/src/iop/at1_sequence_time.hpp', 'core/runtime/src/iop/native_sample_voice.hpp',
                          'runtime/src/iop/at1_sequence_voices.hpp',
                          'runtime/include/at1_sound_control.hpp', 'runtime/src/iop/at1_sound_control.cpp',
                          'core/runtime/src/ee/kernel.cpp', 'core/runtime/src/ee/kernel.hpp',
                          'core/runtime/src/ee/kernel_events.hpp', 'runtime/src/kernel_adapter.hpp',
                          'runtime/src/kernel_adapter.inc', *IOP_KERNEL_SOURCES,
                          'core/runtime/src/iop/sif_protocol.hpp',
                          'core/runtime/src/iop/sif_rpc.inl', 'core/runtime/src/iop/sif_services.inl',
                          'core/runtime/src/iop/spu2_state.hpp', 'runtime/src/iop/at1_spu_mixer.hpp',
                          'core/runtime/src/iop/sif.cpp', 'core/runtime/src/iop/sif.hpp',
                          'core/runtime/src/iop/spu2.cpp', 'core/runtime/src/iop/spu2.hpp', 'runtime/src/disc.cpp')
ADX_SOURCES = ('core/cmake/PS2NativeRuntime.cmake', 'core/licenses/runtime/dr_flac-LICENSE.txt',
               'core/runtime/include/ps2/audio_clock.hpp',
               'core/runtime/include/ps2/adx_cursor.hpp', 'core/runtime/include/ps2/pcm_sample.hpp',
               'core/runtime/include/ps2/wave_pcm.hpp',
               'core/runtime/include/ps2/audio_codec.hpp', 'core/runtime/include/ps2/audio_mix.hpp',
               *AUDIO_RUNTIME_ADAPTERS,
               'core/runtime/include/ps2/native_lossless_music.hpp', 'core/runtime/src/iop/native_lossless_music.cpp',
               'core/runtime/src/iop/native_pcm.hpp',
               'core/runtime/src/iop/native_lossless_reader.inc',
               'core/runtime/src/iop/native_lossless_manifest.inc',
               'core/runtime/src/iop/vendor/dr_flac.h')
GAME_DATA_NATIVE_SOURCES = native(
    'at1_program_image.hpp',
    'at1_installed_rpk.hpp',
    'at1_installed_stream.hpp', 'at1_game_data_layout.hpp', 'at1_game_data_layout.cpp',
)

HOST_SUPPORT_HEADERS = (
    'at1_camera_projection.hpp',
    'at1_ui_layout_data.hpp',
    'at1_hud_layout.hpp',
    'at1_window_ui.hpp',
    'at1_ui_coordinates.hpp',
    'at1_native_ui.hpp',
    'at1_text_renderer.hpp',
    'at1_hud_source.hpp',
    'at1_encounter_hud_carry.hpp',
    'at1_hud_canvas.hpp',
    'at1_ui_canvas.hpp',
    'at1_hud_bridge.hpp',
    'at1_resource_selection.hpp',
    'at1_font_profiles.hpp',
    'at1_input_events.hpp',
    'at1_battle_text.hpp',
    'at1_battle_numbers.hpp',
    'at1_pc_settings_text.hpp',
    'at1_battle_glyphs.hpp',
    'at1_battle_materials.hpp',
)


# One receipt inventory across compilation, PLAYER packaging and SOURCE export.
# Each owner declares dependencies once. Overlap between owners is intentional.
PROJECT_MODULES = tuple(dict.fromkeys((
    *TEXT_NATIVE_SOURCES, *RU_NATIVE_SOURCES, *SYSTEM_NATIVE_SOURCES, *NAME_NATIVE_SOURCES,
    *_TEXTURE_LABEL_LOCAL, *BATTLE_NATIVE_SOURCES, *GAME_DATA_NATIVE_SOURCES,
    *SLICE_NATIVE_SOURCES, *DESKTOP_SOURCES, *native(*HOST_SUPPORT_HEADERS),
    *native('at1_widescreen.hpp', 'at1_fastboot.hpp', 'at1_save_phase_art.hpp', 'at1_fmv_subtitles.hpp',
            'at1_geometry.hpp', 'at1_scene_lists.hpp', 'at1_player_settings.hpp',
            'at1_fastboot.cpp', 'at1_widescreen.cpp'),
)))
CANONICAL_SOURCES = PROJECT_MODULES + tuple(RUNTIME_PREFIX + name for name in RUNTIME_MODULES)


def source_file(root: Path, name: str) -> Path:
    path = root.absolute() / name
    if any(parent.is_symlink() for parent in (path, *path.parents)):
        raise ValueError('canonical native/runtime source is a symlink: ' + str(path))
    if not path.is_file():
        raise ValueError('canonical native/runtime source missing or not regular: ' + str(path))
    return path


@cache
def engine_tool(name: str) -> ModuleType:
    """Use exactly this SOURCE tree, independent of sys.path or cached bytecode."""
    member = RUNTIME_PREFIX + f'core/tools/{name}.py'
    if member not in (PROGRAM_BANK_TOOL, MEDIA_TOOL, DISPATCH_TOOL, VULKAN_TOOL):
        raise ValueError(f'unknown runtime tool: {name}')
    path = source_file(Path(__file__).resolve().parents[1], member)
    module = ModuleType(name)
    module.__file__ = str(path)
    exec(compile(path.read_bytes(), str(path), 'exec', dont_inherit=True), vars(module))
    return module


def check(root: Path, runtime: Path | None = None) -> list[str]:
    runtime = runtime or root / 'upstream/runtime'
    errors = []
    paths = [(root, name) for name in CANONICAL_SOURCES]
    paths.extend((runtime, name) for name in (*RUNTIME_MODULES, *SCENE_CAMERA_HEADERS))
    for directory, name in paths:
        try:
            source_file(directory, name)
        except (OSError, ValueError) as error:
            errors.append(str(error))
    return errors


def main(argv=None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--check', action='store_true', required=True,
                        help='check required player source files')
    parser.add_argument('--project', type=Path, default=Path(__file__).resolve().parents[1])
    parser.add_argument('--runtime', type=Path, help='runtime tree (default: PROJECT/upstream/runtime)')
    args = parser.parse_args(argv)
    errors = check(args.project, args.runtime)
    if errors:
        print('\n'.join(errors), file=sys.stderr)
        return 1
    print('Canonical native source ownership OK.')
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
