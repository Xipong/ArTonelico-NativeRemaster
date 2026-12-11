#!/usr/bin/env python3
"""Canonical source ownership and receipt inventories for the native PC player.

Project adapters compile directly; runtime-owned sources remain in runtime.
Former duplicate paths are rejected rather than populated.
"""
from __future__ import annotations

import argparse
import importlib.util
from pathlib import Path
import sys

def input_source_profiles():
    # This driver is also imported by absolute path with no tools sys.path entry.
    script = Path(__file__).with_name('input_source_profiles.py')
    if not script.is_file() or script.is_symlink():
        raise ValueError('input source profile helper missing/symlink')
    spec = importlib.util.spec_from_file_location('_at1_input_source_profiles', script)
    helper = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(helper)
    return helper


_INPUT_SOURCE_PROFILES = input_source_profiles()
DESKTOP_NATIVE_SOURCES = _INPUT_SOURCE_PROFILES.staged_sources('desktop')
RECIPE_DESKTOP_NATIVE_SOURCES = _INPUT_SOURCE_PROFILES.staged_sources('recipe_desktop')


TEXT_NATIVE_SOURCES = {
    'native/' + name: 'native/' + name
    for name in ('at1_retail_elf.hpp', 'at1_text_bootstrap.hpp', 'at1_text_bootstrap.cpp', 'at1_text_overlay.hpp',
                 'at1_text_overlay.cpp', 'at1_text_flow.hpp')
}

UI_TEXT_NATIVE_SOURCES = {
    'native/' + name: 'native/' + name
    for name in (
        'at1_ui_text.hpp', 'at1_ui_text.cpp',
        'ui/text/catalog.cpp', 'ui/text/source.cpp', 'ui/text/composed.cpp',
        'ui/text/flow.cpp', 'ui/text/labels.cpp', 'ui/text/font.cpp',
        'ui/text/dialogue.cpp', 'ui/text/state.cpp',
        'ui/text/internal.hpp', 'ui/text/labels.hpp',
    )
}

RU_NATIVE_SOURCES = {
    'native/' + name: 'native/' + name
    for name in (
        'at1_text_source.hpp', 'at1_text_heap.hpp', 'at1_font_raster.hpp', 'at1_font_raster.cpp', 'at1_text_renderer.hpp',
        'at1_help_layout.hpp', 'at1_story_controls.hpp', 'at1_story_controls.cpp',
        'at1_input_prompts.hpp', 'at1_input_prompts.cpp', 'at1_text_layout.hpp',
    )
}
RU_NATIVE_SOURCES.update(UI_TEXT_NATIVE_SOURCES)

SYSTEM_NATIVE_SOURCES = {
    'native/' + name: 'native/' + name
    for name in (
        'at1_system_menu.hpp', 'at1_system_menu.cpp', 'at1_native_ui.hpp', 'at1_image_data.hpp', 'at1_text_renderer.hpp', 'at1_ui_coordinates.hpp',
        'at1_window_ui.hpp', 'at1_encounter_hud_carry.hpp', 'at1_pc_settings_model.hpp', 'at1_settings_types.hpp',
        'at1_source_menu_registry.hpp', 'at1_ui_owner.hpp',
        'at1_battle_numbers_source.hpp', 'at1_dialogue_scene.hpp', 'at1_dialogue_anchor_intent.hpp',
    )
}

UI_INSTRUMENTATION_SOURCES = {
    'native/' + name: RU_NATIVE_SOURCES['native/' + name]
    for name in ('at1_input_prompts.cpp', 'at1_input_prompts.hpp',
                 'at1_text_layout.hpp', 'at1_help_layout.hpp')
}
UI_INSTRUMENTATION_SOURCES.update(UI_TEXT_NATIVE_SOURCES)
UI_INSTRUMENTATION_SOURCES.update(SYSTEM_NATIVE_SOURCES)

NAME_NATIVE_SOURCES = {
    'native/at1_name_text.hpp': 'native/at1_name_text.hpp',
    'native/at1_name_text.cpp': 'native/at1_name_text.cpp',
}

TEXTURE_LABEL_NATIVE_SOURCES = {
    'native/' + name: 'native/' + name
    for name in (
        'at1_texture_labels.hpp', 'at1_texture_labels.cpp', 'at1_ui_coordinates.hpp',
        'at1_ui_layout_data.hpp',
        'at1_battle_names.hpp', 'at1_pc_caption_font.hpp', 'at1_battle_commands.hpp', 'at1_map_captions.hpp',
        'at1_caption_image.hpp', 'at1_result_captions.hpp', 'at1_enemy_name_captions.hpp',
        'at1_caption_outline.hpp', 'stb_truetype.h', 'at1_sha256.hpp',
        'at1_hud_source.hpp', 'at1_presented_geometry.hpp', 'at1_utf8.hpp',
    )
}

BATTLE_NATIVE_SOURCES = _INPUT_SOURCE_PROFILES.staged_sources('battle_module')


HD_NATIVE_SOURCES = {
    'upstream/runtime/runtime/src/render/gpu/' + name: 'runtime/src/render/gpu/' + name
    for name in ('at1_hd_textures.hpp', 'at1_hd_textures.cpp', 'display/source.cpp', 'display/source.hpp', 'display/state.hpp',
                 'at1_hd_xxhash.h', 'at1_dds_file.hpp', 'at1_dds.hpp',
                 'pcsx2_replacement_key.hpp', 'replacement_stream.hpp')
}
HD_NATIVE_SOURCES['upstream/runtime/runtime/src/render/at1_asset_input.hpp'] = 'runtime/src/render/at1_asset_input.hpp'
for shader in ('raster_sampling.glsl', 'decoded_texture.glsl', 'indexed_sprite_cell.glsl', 'texture_address.glsl'):
    relative = 'engine/vulkan/shaders/' + shader
    HD_NATIVE_SOURCES['upstream/runtime/' + relative] = relative
# World scene/camera producers owned by the runtime, not project adapters.
SCENE_CAMERA_HEADERS = ('runtime/include/at1_qmap_atlas.hpp',
                        'runtime/include/at1_qmap_material.hpp',
                        'runtime/include/at1_qmap_records.hpp',
                        'runtime/include/at1_room_qmap.hpp',
                        'runtime/include/at1_room_visibility.hpp',
                        'runtime/include/at1_display_source.hpp',
                        'runtime/include/at1_native_capture_source.hpp',
                        'runtime/include/at1_backdrop_source.hpp',
                        'runtime/include/at1_ui_texture_source.hpp',
                        'runtime/include/at1_glyph_cache.hpp',
                        'runtime/include/at1_field_camera.hpp',
                        'runtime/include/at1_scene_source.hpp',
                        'runtime/include/at1_screen_source.hpp',
                        'runtime/include/at1_effect_geometry.hpp',
                        'runtime/include/at1_effect_math.hpp',
                        'runtime/include/at1_effect_camera.hpp',
                        'runtime/include/at1_strip_math.hpp',
                        'runtime/include/at1_ui_screen.hpp',
                        'runtime/include/at1_ui_leaf_source.hpp',
                        'runtime/include/at1_projected_source.hpp',
                        'runtime/include/at1_projected_strip.hpp',
                        'runtime/include/at1_texture_construction_source.hpp',
                        'runtime/include/at1_screen_record_source.hpp',
                        'runtime/include/at1_ribbon_source.hpp',
                        'runtime/include/at1_callback_screen_source.hpp',
                        'runtime/include/at1_geometry_record_source.hpp',
                        'runtime/include/at1_animated_strip_source.hpp',
                        'runtime/include/at1_mesh_source.hpp',
                        'runtime/include/at1_surface_source.hpp',
                        'runtime/include/at1_surface_geometry_source.hpp',
                        'runtime/include/at1_effect_surface_source.hpp',
                        'runtime/include/at1_capture_source.hpp',
                        'runtime/include/at1_effect_graph_state.hpp',
                        'runtime/include/at1_graphics_boot_source.hpp',
                        'runtime/include/at1_graphics_sdk_source.hpp',
                        'runtime/include/at1_frame_finish_source.hpp',
                        'runtime/include/at1_game_cadence.hpp',
                        'runtime/include/at1_resource_lifecycle_source.hpp',
                        'runtime/include/at1_font_source.hpp',
                        'runtime/include/at1_primitive_source.hpp',
                        'runtime/include/at1_screen_material_source.hpp',
                        'runtime/include/at1_scene_camera.hpp',
                        'runtime/include/at1_model_collection.hpp',
                        'runtime/include/at1_model_transform.hpp',
                        'runtime/include/at1_hip_scene.hpp',
                        'runtime/include/at1_depth_buckets.hpp',
                        'runtime/include/at1_hip_game_pose.hpp',
                        'runtime/include/at1_dynamic_blend.hpp',
                        'runtime/include/at1_hip_textures.hpp')
AUDIO_PROJECT_ADAPTERS = (
    'at1_native_music.hpp', 'at1_native_music.cpp', 'at1_audio_contract.hpp',
    'at1_audio_codec.hpp', 'at1_audio_trace.hpp', 'at1_audio_guest_read.inc',
    'at1_audio_trace.inc', 'at1_adx_decoder.cpp', 'at1_mono_audio.hpp',
)

SLICE_NATIVE_SOURCES = {
    'native/' + name: 'native/' + name
    for name in (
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
    'at1_scene_registry.hpp', 'at1_scene_capture.hpp', 'at1_display_resources.hpp', 'at1_surface_resources.hpp', 'at1_native_capture.hpp', 'at1_backdrop_layout.hpp',
    'at1_hse_owner_epoch.hpp', 'at1_hse_timeline.hpp', 'at1_actor_projection.hpp',
    'at1_field_interaction.hpp',
    'at1_battle_targets.hpp', 'at1_battle_targets_source.hpp',
    'at1_battle_initiative.hpp', 'at1_battle_initiative_source.hpp',
    'at1_battle_admission.hpp', 'at1_battle_admission_source.hpp',
)}

DISC_READ_NATIVE_SOURCES = ('native/at1_movie_file.cpp', 'native/at1_movie_file.hpp',
                            'native/at1_movie_read_source.hpp',
                            'native/at1_archive_io.cpp', 'native/at1_archive_io.hpp')
DISC_READ_RUNTIME_ADAPTERS = (
    'runtime/include/ps2/disc.hpp', 'runtime/include/ps2/native_file.hpp', 'runtime/src/disc.cpp',
    'runtime/src/iop/read_deadline.hpp', 'runtime/src/iop/cdvdfsv.cpp',
    'runtime/src/iop/kernel.hpp', 'runtime/src/iop/kernel.cpp', 'runtime/include/ps2/state.hpp',
)

AUDIO_RUNTIME_ADAPTERS = ('runtime/include/ps2/disc.hpp', 'runtime/include/ps2/native_file.hpp', 'runtime/include/ps2/native_lossless_game.hpp',
                          'runtime/src/iop/at1_mono_audio.cpp', 'runtime/src/iop/native_adx.cpp',
                          'runtime/src/iop/native_adx.hpp', 'runtime/src/iop/native_lossless_game.cpp',
                          'runtime/include/at1_sequence_source.hpp', 'runtime/src/iop/voice_dsp.hpp',
                          'runtime/src/iop/at1_ezmidi_bank.cpp', 'runtime/src/iop/at1_ezmidi_bank.hpp',
                          'runtime/src/iop/at1_ezmidi_sequence.hpp', 'runtime/src/iop/at1_sequence_catalog.hpp',
                          'runtime/src/iop/at1_sequence_assets.hpp', 'runtime/src/iop/at1_sequence_gain.hpp',
                          'runtime/src/iop/at1_sequence_pitch.hpp', 'runtime/src/iop/at1_sequence_playback.hpp',
                          'runtime/src/iop/at1_sequence_player.cpp', 'runtime/src/iop/at1_sequence_player.hpp',
                          'runtime/src/iop/at1_sequence_ramp.hpp', 'runtime/src/iop/at1_sequence_source.cpp',
                          'runtime/src/iop/at1_sequence_time.hpp', 'runtime/src/iop/at1_sequence_voice.hpp',
                          'runtime/src/iop/at1_sequence_voices.hpp',
                          'runtime/include/at1_sound_control.hpp', 'runtime/src/iop/at1_sound_control.cpp',
                          'runtime/src/kernel.cpp', 'runtime/src/kernel.hpp',
                          'runtime/src/iop/kernel.cpp', 'runtime/src/iop/kernel.hpp',
                          'runtime/src/iop/sif.cpp', 'runtime/src/iop/sif.hpp',
                          'runtime/src/iop/spu2.cpp', 'runtime/src/iop/spu2.hpp', 'runtime/src/disc.cpp')
ADX_SOURCES = ('runtime/include/ps2/audio_clock.hpp',
               *AUDIO_RUNTIME_ADAPTERS,
               'runtime/src/iop/native_lossless_music.hpp', 'runtime/src/iop/native_lossless_music.cpp',
               'runtime/src/iop/native_pcm.hpp',
               'runtime/src/iop/native_lossless_reader.inc',
               'runtime/src/iop/native_lossless_manifest.inc',
               'runtime/src/iop/vendor/dr_flac.h')
GAME_DATA_NATIVE_SOURCES = {
    'native/at1_installed_rpk.hpp': 'native/at1_installed_rpk.hpp',
    'native/at1_installed_file_source.hpp': 'native/at1_installed_file_source.hpp',
    'native/at1_relative_file_win32.hpp': 'native/at1_relative_file_win32.hpp',
    'native/at1_installed_stream.hpp': 'native/at1_installed_stream.hpp',
    'native/at1_game_data_layout.hpp': 'native/at1_game_data_layout.hpp',
    'native/at1_game_data_layout.cpp': 'native/at1_game_data_layout.cpp',
}

HOST_SUPPORT_HEADERS = (
    'at1_sha256.hpp',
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
    'at1_input_lifecycle.hpp',
    'at1_utf8.hpp',
    'at1_battle_text.hpp',
    'at1_battle_numbers.hpp',
    'at1_named_text.hpp',
    'at1_pc_settings_text.hpp',
    'at1_battle_glyphs.hpp',
    'at1_battle_materials.hpp',
)


def native_profile_sources() -> dict:
    """Canonical modules required by the supported native PC build profile."""
    return {
        **TEXT_NATIVE_SOURCES, **RU_NATIVE_SOURCES, **SYSTEM_NATIVE_SOURCES,
        **NAME_NATIVE_SOURCES, **HD_NATIVE_SOURCES, **TEXTURE_LABEL_NATIVE_SOURCES,
        **BATTLE_NATIVE_SOURCES, **GAME_DATA_NATIVE_SOURCES, **SLICE_NATIVE_SOURCES,
        **{public: path for public, path in DESKTOP_NATIVE_SOURCES.items() if public == path},
        'native/at1_widescreen.hpp': 'native/at1_widescreen.hpp',
        'native/at1_fastboot.hpp': 'native/at1_fastboot.hpp',
        'native/at1_save_phase_art.hpp': 'native/at1_save_phase_art.hpp',
        'native/at1_fmv_subtitles.hpp': 'native/at1_fmv_subtitles.hpp',
        'native/at1_geometry.hpp': 'native/at1_geometry.hpp',
        'native/at1_scene_lists.hpp': 'native/at1_scene_lists.hpp',
        **{'native/' + name: 'native/' + name for name in HOST_SUPPORT_HEADERS},
        **{'upstream/runtime/runtime/include/' + name: 'runtime/include/' + name for name in (
            'ps2/crc32.hpp',
            'at1_authored_hud.hpp', 'at1_battle_hud.hpp', 'at1_caption_geometry.hpp',
            'at1_encounter_gauge.hpp', 'at1_encounter_hud.hpp', 'at1_encounter_hud_assets.hpp')},
        'native/at1_player_settings.hpp': 'native/at1_player_settings.hpp',
    }


def package_native_sources() -> dict[str, str]:
    """The established receipt inventory for PLAYER and SOURCE."""
    return {**native_profile_sources(), **DESKTOP_NATIVE_SOURCES,
            **RECIPE_DESKTOP_NATIVE_SOURCES}


DIRECT_NATIVE_SOURCES = ('native/at1_fastboot.cpp', 'native/at1_widescreen.cpp')


_PACKAGE_PATHS = package_native_sources()


def runtime_native_path(name: str) -> str:
    return _PACKAGE_PATHS['native/' + name]


def source_file(root: Path, name: str) -> Path:
    path = root.absolute() / name
    if any(parent.is_symlink() for parent in (path, *path.parents)):
        raise ValueError('canonical native/runtime source is a symlink: ' + str(path))
    if not path.is_file():
        raise ValueError('canonical native/runtime source missing or not regular: ' + str(path))
    return path


def check(root: Path, runtime: Path | None = None) -> list[str]:
    runtime = runtime or root / 'upstream/runtime'
    errors = []
    sources = package_native_sources()
    paths = [(root, name) for name in (*sources, *DIRECT_NATIVE_SOURCES)]
    paths.extend((runtime, name) for name in SCENE_CAMERA_HEADERS)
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
