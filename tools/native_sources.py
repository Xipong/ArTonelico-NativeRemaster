#!/usr/bin/env python3
"""Canonical project -> runtime source map and retained mirror maintenance.

Keys are relative to the project; destinations are relative to the runtime tree
(upstream/runtime in a normal checkout or SOURCE archive). Receipt profiles also include files with a single runtime owner; those files
never enter mirror maintenance. Only remaining distinct canonical/runtime
pairs need synchronization.
"""
from __future__ import annotations

import argparse
import importlib.util
import json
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
            'runtime/src/gs/gpu/' if name == 'at1_native_ui_bridge.hpp' else
            'runtime/' + ('src/' if name.endswith('.cpp') else 'include/')) + name
            for name in filenames}


TEXT_NATIVE_SOURCES = {
    'native/' + name: 'native/' + name
    for name in ('at1_text_bootstrap.hpp', 'at1_text_bootstrap.cpp', 'at1_text_overlay.hpp',
                 'at1_text_overlay.cpp', 'at1_text_flow.hpp')
}

RU_NATIVE_SOURCES = {
    public: public if public.endswith(('.cpp', 'at1_text_source.hpp', 'at1_help_layout.hpp',
                                      'at1_text_layout.hpp', 'at1_font_raster.hpp',
                                      'at1_story_controls.hpp', 'at1_text_heap.hpp',
                                      'at1_ui_text.hpp', 'at1_input_prompts.hpp')) else staged
    for public, staged in native_mirrors(
        'at1_text_source.hpp', 'at1_text_heap.hpp', 'at1_font_raster.hpp', 'at1_font_raster.cpp', 'at1_text_renderer.hpp',
        'at1_ui_text.hpp', 'at1_ui_text.cpp', 'at1_help_layout.hpp', 'at1_story_controls.hpp', 'at1_story_controls.cpp',
        'at1_input_prompts.hpp', 'at1_input_prompts.cpp', 'at1_text_layout.hpp',
    ).items()
}

SYSTEM_NATIVE_SOURCES = {
    public: public if public.endswith(('.cpp', 'at1_system_menu.hpp', 'at1_pc_settings_model.hpp',
                                      'at1_battle_numbers_source.hpp')) else staged
    for public, staged in native_mirrors(
        'at1_system_menu.hpp', 'at1_system_menu.cpp', 'at1_native_ui.hpp', 'at1_text_renderer.hpp', 'at1_ui_coordinates.hpp',
        'at1_window_ui.hpp', 'at1_pc_settings_model.hpp', 'at1_battle_numbers_source.hpp',
    ).items()
}
SYSTEM_NATIVE_SOURCES['native/at1_native_ui_bridge.hpp'] = 'native/at1_native_ui_bridge.hpp'

NAME_NATIVE_SOURCES = {
    'native/at1_name_text.hpp': 'native/at1_name_text.hpp',
    'native/at1_name_text.cpp': 'native/at1_name_text.cpp',
}

TEXTURE_LABEL_NATIVE_SOURCES = {
    public: public if public.endswith(('.cpp', 'at1_battle_names.hpp', 'at1_battle_commands.hpp',
                                      'at1_rodin_pc_font.hpp', 'at1_texture_labels.hpp',
                                      'at1_native_packets.hpp', 'at1_caption_transport.hpp', 'at1_utf8.hpp',
                                      'at1_hud_packets.hpp', 'at1_ui_layout_data.hpp')) else staged
    for public, staged in native_mirrors(
        'at1_texture_labels.hpp', 'at1_texture_labels.cpp', 'at1_ui_coordinates.hpp',
        'at1_ui_layout_data.hpp',
        'at1_battle_names.hpp', 'at1_rodin_pc_font.hpp', 'at1_battle_commands.hpp',
        'at1_native_packets.hpp', 'at1_hud_packets.hpp', 'at1_caption_transport.hpp', 'at1_utf8.hpp',
    ).items()
}

BATTLE_NATIVE_SOURCES = _INPUT_SOURCE_PROFILES.staged_sources('battle_module')


HD_NATIVE_SOURCES = {
    'upstream/runtime/runtime/src/gs/gpu/' + name: 'runtime/src/gs/gpu/' + name
    for name in ('at1_hd_textures.hpp', 'at1_hd_textures.cpp', 'at1_hd_gpu.inc',
                 'at1_hd_xxhash.h', 'at1_dds_file.hpp', 'at1_dds.hpp',
                 'pcsx2_replacement_key.hpp', 'replacement_stream.hpp', 'hwdraw.wgsl')
}
HD_SAMPLING_SOURCE = 'upstream/runtime/runtime/src/gs/gpu/hwdraw.wgsl'
SLICE_NATIVE_SOURCES = {
    public: public if public.endswith(('.cpp', '.inc')) or public in (
        'native/at1_event_script.hpp',
        'native/at1_event_vm.hpp',
        'native/at1_item_effects.hpp',
        'native/at1_scene_registry.hpp',
        'native/at1_model_resource.hpp',
        'native/at1_model_sha256.hpp',
        'native/at1_model_resource_hooks.hpp',
        'native/at1_resource_identity.hpp',
        'native/at1_resource_manifest.hpp',
        'native/at1_native_resources.hpp',
        'native/at1_resource_file.hpp',
        'native/at1_resource_package.hpp',
        'native/at1_resource_provider.hpp',
        'native/at1_native_lzr.hpp',
        'native/at1_native_strings.hpp',
        'native/at1_native_memory.hpp',
        'native/at1_audio_codec.hpp',
        'native/at1_native_music.hpp',
        'native/at1_audio_contract.hpp',
        'native/at1_audio_trace.hpp',
        'native/at1_audio_loop_contract.hpp',
        'native/at1_scene_capture.hpp',
        'native/at1_scene_provenance.hpp',
        'native/at1_hse_owner_epoch.hpp',
        'native/at1_hse_actor_session.hpp',
        'native/at1_hse_owner_layout.hpp',
        'native/at1_hse_source_signatures.hpp',
        'native/at1_hse_hook_contexts.hpp',
        'native/at1_hse_register_bridge.hpp',
        'native/at1_hse_source_calls.hpp',
        'native/at1_hse_owner_observation.hpp',
        'native/at1_hse_provisional_ranges.hpp',
        'native/at1_hse_owner_hooks.hpp',
        'native/at1_hse_source_adapter.hpp',
        'native/at1_hse_dma_hooks.hpp',
    ) else staged
    for public, staged in native_mirrors(
    'at1_native_resources.hpp', 'at1_native_resources.cpp', 'at1_native_lzr.hpp',
    'at1_native_lzr.cpp', 'at1_native_strings.hpp', 'at1_native_strings.cpp',
    'at1_native_memory.hpp', 'at1_native_memory.cpp', 'at1_native_music.hpp', 'at1_native_music.cpp',
    'at1_audio_codec.hpp', 'at1_audio_contract.hpp', 'at1_audio_trace.hpp',
    'at1_audio_loop_contract.hpp', 'at1_audio_guest_read.inc', 'at1_audio_trace.inc',
    'at1_audio_replacement.inc', 'at1_audio_loop.inc', 'at1_audio_adx.inc',
    'at1_resource_manifest.hpp', 'at1_event_script.hpp', 'at1_event_script.cpp',
    'at1_resource_identity.hpp', 'at1_resource_provider.hpp', 'at1_resource_package.hpp',
    'at1_resource_package.cpp', 'at1_resource_file.hpp', 'at1_resource_file.cpp', 'at1_event_vm.hpp',
    'at1_item_effects.hpp', 'at1_scene_registry.hpp', 'at1_scene_capture.hpp',
    'at1_hse_owner_epoch.hpp', 'at1_hse_actor_session.hpp', 'at1_hse_owner_layout.hpp',
    'at1_hse_source_signatures.hpp', 'at1_hse_hook_contexts.hpp', 'at1_hse_register_bridge.hpp',
    'at1_hse_source_calls.hpp', 'at1_hse_owner_hooks.hpp', 'at1_hse_source_adapter.hpp',
    'at1_hse_owner_observation.hpp', 'at1_hse_provisional_ranges.hpp', 'at1_hse_dma_hooks.hpp',
    'at1_model_resource.hpp', 'at1_model_sha256.hpp', 'at1_model_resource_hooks.hpp',
    'at1_scene_provenance.hpp',
).items()}

ADX_SOURCES = ('runtime/include/ps2/audio_clock.hpp', 'runtime/include/ps2/native_lossless_game.hpp', 'runtime/src/iop/native_adx.hpp', 'runtime/src/iop/native_adx.cpp',
               'runtime/src/iop/native_lossless_music.hpp', 'runtime/src/iop/native_lossless_music.cpp',
               'runtime/src/iop/native_lossless_reader.inc',
               'runtime/src/iop/native_lossless_manifest.inc',
               'runtime/src/iop/native_music_source.hpp',
               'runtime/src/iop/native_music_source_block.hpp',
               'runtime/src/iop/native_music_replacement.hpp',
               'runtime/src/iop/native_lossless_game.cpp', 'runtime/src/iop/vendor/dr_flac.h')
GAME_DATA_NATIVE_SOURCES = {
    'native/at1_installed_rpk.hpp': 'native/at1_installed_rpk.hpp',
    'native/at1_installed_stream.hpp': 'native/at1_installed_stream.hpp',
    'native/at1_game_data_layout.hpp': 'native/at1_game_data_layout.hpp',
    'native/at1_game_data_layout.cpp': 'native/at1_game_data_layout.cpp',
}

HOST_SUPPORT_HEADERS = {
    'at1_sha256.hpp': ('native/at1_model_sha256.hpp',
                       'native/at1_text_overlay.cpp'),
    'at1_camera_projection.hpp': ('runtime/include/ps2/native_video.hpp', 'native/at1_widescreen.hpp',
                                  'runtime/include/at1_ui_coordinates.hpp', 'runtime/include/at1_scene_visibility.hpp',
                                  'runtime/src/gs/gpu/gpu.hpp', 'runtime/src/gs/gpu/hwdraw.hpp'),
    'at1_ui_layout_data.hpp': ('native/at1_hud_layout.hpp', 'runtime/include/at1_window_ui.hpp',
                              'native/at1_battle_commands.hpp', 'native/at1_battle_names.hpp',
                              'native/at1_texture_labels.cpp'),
    'at1_hud_layout.hpp': ('runtime/include/at1_authored_hud.hpp', 'native/at1_hud_canvas.hpp',
                          'runtime/src/gs/gpu/at1_hud_gpu.inc'),
    'at1_window_ui.hpp': ('host/desktop_input.hpp', 'runtime/src/gs/gs.cpp', 'runtime/src/gs/gpu/gpu.hpp',
                          'native/at1_hud_canvas.hpp'),
    'at1_ui_coordinates.hpp': ('host/desktop_input.hpp', 'runtime/include/at1_window_ui.hpp', 'runtime/include/at1_native_ui.hpp',
                               'native/at1_hud_packets.hpp'),
    'at1_native_ui.hpp': ('host/desktop_input.hpp', 'runtime/include/at1_window_ui.hpp', 'runtime/include/at1_text_renderer.hpp'),
    'at1_text_renderer.hpp': ('native/at1_ui_text.cpp', 'native/at1_system_menu.cpp'),
    'at1_hud_packets.hpp': ('native/at1_native_packets.hpp',),
    'at1_hud_canvas.hpp': ('runtime/src/gs/gpu/gpu.cpp',),
    'at1_ui_canvas.hpp': ('native/at1_hud_canvas.hpp', 'runtime/src/gs/gpu/at1_hud_gpu.inc'),
    'at1_hud_bridge.hpp': ('runtime/src/gs/gpu/gpu.cpp',),
    'at1_resource_selection.hpp': ('native/at1_text_bootstrap.cpp', 'runtime/src/gs/gpu/at1_hd_textures.cpp', 'runtime/src/iop/native_lossless_game.cpp'),
    'at1_font_profiles.hpp': ('native/at1_text_bootstrap.cpp', 'native/at1_system_menu.cpp', 'host/window.cpp'),
    'at1_input_events.hpp': ('host/input_dispatcher.hpp', 'runtime/include/ps2/system.hpp'),
    'at1_input_lifecycle.hpp': ('host/at1_host_input.hpp',),
    'at1_utf8.hpp': ('host/quickmenu.cpp', 'native/at1_texture_labels.cpp', 'native/at1_text_overlay.cpp', 'native/at1_resource_selection.hpp'),
    'at1_battle_text.hpp': ('native/at1_texture_labels.cpp',),
    'at1_battle_numbers.hpp': ('runtime/src/gs/gpu/gpu.cpp',),
    'at1_named_text.hpp': ('native/at1_battle_text.hpp', 'native/at1_pc_settings_text.hpp', 'native/at1_battle_numbers.hpp'),
    'at1_pc_settings_text.hpp': ('native/at1_pc_settings_model.hpp',
                                 'native/at1_system_menu.cpp', 'host/window.cpp'),
    'at1_battle_glyphs.hpp': ('native/at1_texture_labels.cpp', 'runtime/src/gs/gpu/gpu.cpp'),
    'at1_battle_materials.hpp': ('native/at1_texture_labels.cpp',
                                 'runtime/src/gs/gpu/gpu.cpp'),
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
        **{'native/' + name: ('native/' if name in ('at1_input_events.hpp', 'at1_input_lifecycle.hpp', 'at1_utf8.hpp',
                            'at1_sha256.hpp', 'at1_resource_selection.hpp', 'at1_font_profiles.hpp',
                            'at1_camera_projection.hpp', 'at1_hud_layout.hpp', 'at1_hud_canvas.hpp',
                            'at1_hud_bridge.hpp', 'at1_ui_canvas.hpp', 'at1_hud_packets.hpp',
                            'at1_battle_glyphs.hpp', 'at1_battle_materials.hpp', 'at1_battle_numbers.hpp',
                            'at1_battle_text.hpp', 'at1_named_text.hpp', 'at1_pc_settings_text.hpp',
                            'at1_ui_layout_data.hpp')
                            else 'runtime/include/') + name for name in HOST_SUPPORT_HEADERS},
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
    """All retained tracked byte-identical copies, including receipt groups."""
    return {public: staged for public, staged in package_native_sources().items()
            if public not in (staged, 'upstream/runtime/' + staged)}


def runtime_native_path(name: str) -> str:
    """Resolve explicit mappings; historical runtime-only owners use normal paths."""
    mapped = package_native_sources().get('native/' + name)
    return mapped if mapped is not None else native_mirrors(name)['native/' + name]


def _file(root: Path, name: str, *, missing_ok: bool = False) -> Path:
    path = root.absolute() / name
    if any(parent.is_symlink() for parent in (path, *path.parents)):
        raise ValueError('canonical native/runtime source is a symlink: ' + str(path))
    if not path.is_file():
        if not (missing_ok and not path.exists()):
            raise ValueError('canonical native/runtime source missing or not regular: ' + str(path))
    return path


def mirror_errors(project: Path, runtime: Path, sources: dict[str, str]) -> list[str]:
    """Exact byte identity; missing files and symlink ancestors fail closed."""
    errors = []
    for public, staged in sources.items():
        try:
            canonical, mirror = _file(project, public), _file(runtime, staged)
            if canonical.read_bytes() != mirror.read_bytes():
                errors.append('canonical native/runtime source mismatch: ' + staged)
        except (OSError, ValueError) as error:
            errors.append(str(error))
    return errors


def check(root: Path, runtime: Path | None = None) -> list[str]:
    """Report all retained mirror drift without writes."""
    runtime = root / 'upstream/runtime' if runtime is None else runtime
    return mirror_errors(root, runtime, tracked_mirrors())


def sync(root: Path, runtime: Path | None = None) -> int:
    """Copy canonical bytes to retained mirrors.

    Preflight the entire source/destination list before writing anything. A
    missing mirror can be restored if its real parent directory exists.
    """
    runtime = root / 'upstream/runtime' if runtime is None else runtime
    errors = []
    pending = []
    for public, staged in tracked_mirrors().items():
        try:
            data = _file(root, public).read_bytes()
            destination = _file(runtime, staged, missing_ok=True)
            if not destination.parent.is_dir():
                raise ValueError('mirror parent missing: ' + str(destination.parent))
            if not destination.exists() or destination.read_bytes() != data:
                pending.append((destination, data))
        except (OSError, ValueError) as error:
            errors.append(str(error))
    if errors:
        raise ValueError('\n'.join(errors))
    for destination, data in pending:
        destination.write_bytes(data)
    return len(pending)


def main(argv=None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    mode = parser.add_mutually_exclusive_group(required=True)
    mode.add_argument('--check', action='store_true', help='read-only check of all retained copies')
    mode.add_argument('--sync', action='store_true', help='copy canonical sources to retained mirrors, then check')
    mode.add_argument('--list', action='store_true', help='show canonical, runtime paths and retained receipt groups')
    parser.add_argument('--project', type=Path, default=Path(__file__).resolve().parents[1])
    parser.add_argument('--runtime', type=Path, help='runtime tree (default: PROJECT/upstream/runtime)')
    args = parser.parse_args(argv)
    if args.list:
        print(json.dumps({'runtime_prefix': 'upstream/runtime',
                          'mirrors': [{'canonical': canonical, 'runtime': staged,
                                       'retained_for': 'runtime and package receipt'}
                                      for canonical, staged in sorted(tracked_mirrors().items())]}, indent=2))
        return 0
    try:
        if args.sync:
            print(f'Synchronized {sync(args.project, args.runtime)} canonical consumer file(s).')
        errors = check(args.project, args.runtime)
    except (OSError, ValueError) as error:
        errors = [str(error)]
    if errors:
        print('\n'.join(errors), file=sys.stderr)
        return 1
    print(f'Checked {len(tracked_mirrors())} mirrors.')
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
