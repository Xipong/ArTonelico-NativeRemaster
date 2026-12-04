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
POINTER_NATIVE_SOURCES = _INPUT_SOURCE_PROFILES.staged_sources('evd')
DESKTOP_NATIVE_SOURCES = _INPUT_SOURCE_PROFILES.staged_sources('desktop')
RECIPE_DESKTOP_NATIVE_SOURCES = _INPUT_SOURCE_PROFILES.staged_sources('recipe_desktop')


def native_mirrors(*filenames: str) -> dict[str, str]:
    """Former runtime paths for native adapters, including the host settings owner."""
    return {'native/' + name: ('host/' if name == 'at1_player_settings.hpp' else
            'runtime/src/render/gpu/' if name == 'at1_native_ui_bridge.hpp' else
            'runtime/' + ('src/' if name.endswith('.cpp') else 'include/')) + name
            for name in filenames}


TEXT_NATIVE_SOURCES = {
    'native/' + name: 'native/' + name
    for name in ('at1_text_bootstrap.hpp', 'at1_text_bootstrap.cpp', 'at1_text_overlay.hpp',
                 'at1_text_overlay.cpp', 'at1_text_flow.hpp')
}

RU_NATIVE_SOURCES = {
    'native/' + name: 'native/' + name
    for name in (
        'at1_text_source.hpp', 'at1_text_heap.hpp', 'at1_font_raster.hpp', 'at1_font_raster.cpp', 'at1_text_renderer.hpp',
        'at1_ui_text.hpp', 'at1_ui_text.cpp', 'at1_help_layout.hpp', 'at1_story_controls.hpp', 'at1_story_controls.cpp',
        'at1_input_prompts.hpp', 'at1_input_prompts.cpp', 'at1_text_layout.hpp',
    )
}

SYSTEM_NATIVE_SOURCES = {
    'native/' + name: 'native/' + name
    for name in (
        'at1_system_menu.hpp', 'at1_system_menu.cpp', 'at1_native_ui.hpp', 'at1_text_renderer.hpp', 'at1_ui_coordinates.hpp',
        'at1_window_ui.hpp', 'at1_encounter_hud_carry.hpp', 'at1_pc_settings_model.hpp',
        'at1_battle_numbers_source.hpp', 'at1_dialogue_scene.hpp', 'at1_dialogue_anchor_intent.hpp',
    )
}
SYSTEM_NATIVE_SOURCES['native/at1_native_ui_bridge.hpp'] = 'native/at1_native_ui_bridge.hpp'

UI_INSTRUMENTATION_SOURCES = {
    'native/' + name: RU_NATIVE_SOURCES['native/' + name]
    for name in ('at1_ui_text.cpp', 'at1_ui_text.hpp', 'at1_input_prompts.cpp', 'at1_input_prompts.hpp',
                 'at1_text_layout.hpp', 'at1_help_layout.hpp')
}
UI_INSTRUMENTATION_SOURCES.update({
    name: staged for name, staged in SYSTEM_NATIVE_SOURCES.items() if name != 'native/at1_native_ui_bridge.hpp'
})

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
    for name in ('at1_hd_textures.hpp', 'at1_hd_textures.cpp', 'at1_hd_gpu.inc',
                 'at1_hd_xxhash.h', 'at1_dds_file.hpp', 'at1_dds.hpp',
                 'pcsx2_replacement_key.hpp', 'replacement_stream.hpp', 'hwdraw.wgsl')
}
HD_SAMPLING_SOURCE = 'upstream/runtime/runtime/src/render/gpu/hwdraw.wgsl'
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
                        'runtime/include/at1_ui_screen.hpp',
                        'runtime/include/at1_ui_leaf_source.hpp',
                        'runtime/include/at1_projected_source.hpp',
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
                        'runtime/include/at1_hip_game_pose.hpp',
                        'runtime/include/at1_hip_textures.hpp')
RETIRED_PROJECT_MIRRORS = ('native/at1_hd_sampling.wgsl', 'native/at1_scene_source.hpp',
                           'native/at1_hip_scene.hpp')
AUDIO_PROJECT_ADAPTERS = (
    'at1_native_music.hpp', 'at1_native_music.cpp', 'at1_audio_contract.hpp',
    'at1_audio_codec.hpp', 'at1_audio_trace.hpp', 'at1_audio_guest_read.inc',
    'at1_audio_trace.inc', 'at1_audio_adx.inc', 'at1_mono_audio.hpp',
)

SLICE_NATIVE_SOURCES = {
    'native/' + name: 'native/' + name
    for name in (
    'at1_native_resources.hpp', 'at1_native_resources.cpp', 'at1_native_lzr.hpp',
    'at1_native_lzr.cpp', 'at1_native_strings.hpp', 'at1_native_strings.cpp',
    'at1_native_memory.hpp', 'at1_native_memory.cpp', *AUDIO_PROJECT_ADAPTERS,
    'at1_native_controller.hpp', 'at1_native_controller.cpp',
    'at1_card_service.hpp', 'at1_card_service.cpp',
    'at1_movie_file.hpp', 'at1_movie_file.cpp',
    'at1_field_grid.hpp', 'at1_field_collision.hpp', 'at1_field_collision_source.hpp', 'at1_field_support.hpp',
    'at1_room_objects.hpp', 'at1_room_objects_source.hpp', 'at1_room_volume_index.hpp', 'at1_room_geometry.hpp',
    'at1_room_tick.hpp', 'at1_room_tick_source.hpp',
    'at1_field_movement.hpp', 'at1_field_movement_source.hpp', 'at1_field_volumes.hpp',
    'at1_resource_manifest.hpp', 'at1_event_script.hpp', 'at1_event_script.cpp', 'at1_event_executor.cpp', 'at1_event_state.hpp',
    'at1_archive_io.hpp', 'at1_archive_io.cpp',
    'at1_resource_identity.hpp', 'at1_resource_provider.hpp', 'at1_resource_package.hpp',
    'at1_resource_package.cpp', 'at1_resource_file.hpp', 'at1_resource_file.cpp', 'at1_event_vm.hpp',
    'at1_item_effects.hpp', 'at1_scene_registry.hpp', 'at1_scene_capture.hpp', 'at1_display_resources.hpp', 'at1_surface_resources.hpp', 'at1_native_capture.hpp', 'at1_backdrop_layout.hpp',
    'at1_hse_owner_epoch.hpp', 'at1_hse_timeline.hpp', 'at1_actor_projection.hpp', 'at1_model_sha256.hpp',
    'at1_field_interaction.hpp',
    'at1_battle_targets.hpp', 'at1_battle_targets_source.hpp',
    'at1_battle_initiative.hpp', 'at1_battle_initiative_source.hpp',
    'at1_battle_admission.hpp', 'at1_battle_admission_source.hpp',
)}

AUDIO_RUNTIME_ADAPTERS = ('runtime/include/ps2/disc.hpp', 'runtime/include/ps2/native_lossless_game.hpp',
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
               'runtime/src/iop/native_lossless_reader.inc',
               'runtime/src/iop/native_lossless_manifest.inc',
               'runtime/src/iop/native_music_source.hpp',
               'runtime/src/iop/native_music_source_block.hpp',
               'runtime/src/iop/vendor/dr_flac.h')
GAME_DATA_NATIVE_SOURCES = {
    'native/at1_installed_rpk.hpp': 'native/at1_installed_rpk.hpp',
    'native/at1_installed_stream.hpp': 'native/at1_installed_stream.hpp',
    'native/at1_game_data_layout.hpp': 'native/at1_game_data_layout.hpp',
    'native/at1_game_data_layout.cpp': 'native/at1_game_data_layout.cpp',
}

HOST_SUPPORT_HEADERS = {
    'at1_sha256.hpp': ('native/at1_model_sha256.hpp',
                       'native/at1_text_overlay.cpp', 'native/at1_caption_outline.hpp'),
    'at1_camera_projection.hpp': ('runtime/include/ps2/native_video.hpp', 'native/at1_widescreen.hpp',
                                  'native/at1_ui_coordinates.hpp', 'runtime/include/at1_scene_visibility.hpp',
                                  'runtime/src/render/gpu/gpu.hpp', 'runtime/src/render/gpu/hwdraw.hpp'),
    'at1_ui_layout_data.hpp': ('native/at1_hud_layout.hpp', 'native/at1_window_ui.hpp',
                              'native/at1_battle_commands.hpp', 'native/at1_battle_names.hpp',
                              'native/at1_texture_labels.cpp'),
    'at1_hud_layout.hpp': ('runtime/include/at1_authored_hud.hpp', 'native/at1_hud_canvas.hpp',
                          'runtime/src/render/gpu/at1_hud_gpu.inc'),
    'at1_window_ui.hpp': ('host/desktop_input.hpp', 'runtime/src/render/renderer.cpp', 'runtime/src/render/gpu/gpu.hpp',
                          'native/at1_hud_canvas.hpp'),
    'at1_ui_coordinates.hpp': ('host/desktop_input.hpp', 'native/at1_window_ui.hpp', 'native/at1_native_ui.hpp',
                               'native/at1_hud_source.hpp'),
    'at1_native_ui.hpp': ('host/desktop_input.hpp', 'native/at1_window_ui.hpp', 'native/at1_text_renderer.hpp'),
    'at1_text_renderer.hpp': ('native/at1_ui_text.cpp', 'native/at1_system_menu.cpp'),
    'at1_hud_source.hpp': ('runtime/include/at1_screen_source.hpp', 'native/at1_hud_canvas.hpp'),
    'at1_encounter_hud_carry.hpp': ('runtime/src/render/renderer.cpp', 'runtime/src/render/gpu/gpu.cpp'),
    'at1_hud_canvas.hpp': ('runtime/src/render/gpu/gpu.cpp',),
    'at1_ui_canvas.hpp': ('native/at1_hud_canvas.hpp', 'runtime/src/render/gpu/at1_hud_gpu.inc'),
    'at1_hud_bridge.hpp': ('runtime/src/render/gpu/gpu.cpp',),
    'at1_resource_selection.hpp': ('native/at1_text_bootstrap.cpp', 'runtime/src/render/gpu/at1_hd_textures.cpp', 'runtime/src/iop/native_lossless_game.cpp'),
    'at1_font_profiles.hpp': ('native/at1_text_bootstrap.cpp', 'native/at1_system_menu.cpp', 'host/window.cpp'),
    'at1_input_events.hpp': ('host/input_dispatcher.hpp', 'host/source_pad_projection.hpp', 'runtime/include/ps2/system.hpp'),
    'at1_input_lifecycle.hpp': ('host/at1_host_input.hpp',),
    'at1_utf8.hpp': ('host/quickmenu.cpp', 'native/at1_texture_labels.cpp', 'native/at1_text_overlay.cpp', 'native/at1_resource_selection.hpp'),
    'at1_battle_text.hpp': ('native/at1_texture_labels.cpp',),
    'at1_battle_numbers.hpp': ('runtime/src/render/gpu/gpu.cpp',),
    'at1_named_text.hpp': ('native/at1_battle_text.hpp', 'native/at1_pc_settings_text.hpp', 'native/at1_battle_numbers.hpp'),
    'at1_pc_settings_text.hpp': ('native/at1_pc_settings_model.hpp',
                                 'native/at1_system_menu.cpp', 'host/window.cpp'),
    'at1_battle_glyphs.hpp': ('native/at1_texture_labels.cpp', 'runtime/src/render/gpu/gpu.cpp'),
    'at1_battle_materials.hpp': ('native/at1_texture_labels.cpp',
                                 'runtime/src/render/gpu/gpu.cpp'),
}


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
            'at1_authored_hud.hpp', 'at1_battle_hud.hpp', 'at1_caption_geometry.hpp',
            'at1_encounter_gauge.hpp', 'at1_encounter_hud.hpp', 'at1_encounter_hud_assets.hpp',
            'at1_encounter_hud_qa.hpp')},
        'native/at1_player_settings.hpp': 'native/at1_player_settings.hpp',
    }


def package_native_sources() -> dict[str, str]:
    """The established receipt inventory for PLAYER and SOURCE."""
    return {**native_profile_sources(), **DESKTOP_NATIVE_SOURCES,
            **RECIPE_DESKTOP_NATIVE_SOURCES}


DIRECT_NATIVE_SOURCES = ('native/at1_fastboot.cpp', 'native/at1_widescreen.cpp')


def direct_cmake_source(public: str) -> str:
    # Private audio fragments are included by the canonical music TU.
    name = 'at1_native_music.cpp' if public.endswith('.inc') else Path(public).name
    return '${AT1_NATIVE_SOURCE_DIR}/' + name


def direct_native_source(project: Path, runtime: Path, cmake: str, public: str) -> Path:
    """The runtime compiles the project TU directly, not a staged mirror."""
    if direct_cmake_source(public) not in cmake:
        raise ValueError('native source absent from runtime CMake consumer: ' + public)
    retired = runtime / native_mirrors(Path(public).name)[public]
    if retired.exists() or retired.is_symlink():
        raise ValueError('retired native runtime mirror: ' + public)
    if public.endswith('.inc'):
        owner = _file(project, 'native/at1_native_music.cpp').read_text()
        if owner.splitlines().count('#include "' + Path(public).name + '"') != 1:
            raise ValueError('native audio fragment missing or repeated in its owner: ' + public)
    return _file(project, public)


def tracked_mirrors() -> dict[str, str]:
    """Unexpected duplicate mappings; the supported build must have none."""
    return {public: staged for public, staged in package_native_sources().items()
            if public not in (staged, 'upstream/runtime/' + staged)}


def runtime_native_path(name: str) -> str:
    """Resolve explicit mappings; historical runtime-only owners use normal paths."""
    mapped = package_native_sources().get('native/' + name)
    return mapped if mapped is not None else native_mirrors(name)['native/' + name]


def _file(root: Path, name: str) -> Path:
    path = root.absolute() / name
    if any(parent.is_symlink() for parent in (path, *path.parents)):
        raise ValueError('canonical native/runtime source is a symlink: ' + str(path))
    if not path.is_file():
        raise ValueError('canonical native/runtime source missing or not regular: ' + str(path))
    return path


def check_project_mirrors(root: Path) -> None:
    for name in RETIRED_PROJECT_MIRRORS:
        path = root / name
        if path.exists() or path.is_symlink():
            raise ValueError('retired project mirror of runtime owner: ' + name)


def check(root: Path, runtime: Path | None = None) -> list[str]:
    """Reject duplicate source mappings and restored retired copies."""
    runtime = root / 'upstream/runtime' if runtime is None else runtime
    errors = ['duplicate native source mapping: ' + public + ' -> ' + staged
              for public, staged in tracked_mirrors().items()]
    try:
        check_project_mirrors(root)
    except ValueError as error:
        errors.append(str(error))
    try:
        cmake = _file(runtime, 'CMakeLists.txt').read_text(encoding='utf-8')
    except (OSError, ValueError) as error:
        return errors + [str(error)]
    sources = package_native_sources()
    for public in sorted(set(DIRECT_NATIVE_SOURCES) |
                         {name for name, owner in sources.items() if name == owner}):
        try:
            direct_native_source(root, runtime, cmake, public)
        except (OSError, ValueError) as error:
            errors.append(str(error))
    for name in SCENE_CAMERA_HEADERS:
        try:
            _file(runtime, name)
        except (OSError, ValueError) as error:
            errors.append(str(error))
    return errors


def main(argv=None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--check', action='store_true', required=True,
                        help='reject duplicate mappings and restored retired sources')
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
