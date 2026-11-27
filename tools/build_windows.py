#!/usr/bin/env python3
"""Build the game-specific native Windows/SDL2/wgpu executable with shared SDKs.

The Linux translator emits C++, but every shipped object is compiled by Windows
llvm-mingw. A persistent Ninja workspace reuses game and runtime objects between
agent-storage runs; each invocation still publishes its own source-bound output.
"""
from __future__ import annotations
import argparse
import ast
from contextlib import ExitStack

import hashlib
import importlib.util
import json
import os
from pathlib import Path
import posixpath
import re
import shutil
import struct
import subprocess
import sys
import time


def font_profile_tools():
    path = Path(__file__).with_name('font_profiles.py')
    spec = importlib.util.spec_from_file_location('_at1_font_profiles', path)
    if not spec or not spec.loader:
        raise ValueError('missing font profile tool')
    helper = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(helper)
    return helper


def ui_layout_tools():
    path = Path(__file__).with_name('ui_layout.py')
    spec = importlib.util.spec_from_file_location('_at1_ui_layout', path)
    if not spec or not spec.loader:
        raise ValueError('missing UI layout tool')
    helper = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(helper)
    return helper


def build_workspace_tools():
    """Also support exporters importing this driver without tools on sys.path."""
    script = Path(__file__).resolve().with_name('build_workspace.py')
    name = '_at1_build_workspace_' + hashlib.sha256(str(script).encode()).hexdigest()[:12]
    if name not in sys.modules:
        spec = importlib.util.spec_from_file_location(name, script)
        helper = importlib.util.module_from_spec(spec)
        sys.modules[name] = helper
        try:
            spec.loader.exec_module(helper)
        except Exception:
            sys.modules.pop(name, None)
            raise
    return sys.modules[name]


def build_optimization_tools():
    """Keep the optimization policy usable by absolute-path driver imports."""
    script = Path(__file__).resolve().with_name('build_optimization.py')
    name = '_at1_build_optimization_' + hashlib.sha256(str(script).encode()).hexdigest()[:12]
    if name not in sys.modules:
        spec = importlib.util.spec_from_file_location(name, script)
        helper = importlib.util.module_from_spec(spec)
        sys.modules[name] = helper
        try:
            spec.loader.exec_module(helper)
        except Exception:
            sys.modules.pop(name, None)
            raise
    return sys.modules[name]


def digest(path: Path) -> str:
    h = hashlib.sha256()
    with path.open('rb') as stream:
        for chunk in iter(lambda: stream.read(4 << 20), b''):
            h.update(chunk)
    return h.hexdigest()


def hook_script(mode: str) -> Path:
    return Path(__file__).resolve().with_name('instrument_' + mode + '_units.py')


def apply_api_transform(script: Path, source: Path, destination: Path, elf: Path, **options) -> dict:
    """Apply one mandatory source-bound stage through its public API."""
    spec = importlib.util.spec_from_file_location('_at1_build_' + script.stem, script)
    helper = importlib.util.module_from_spec(spec)
    sys.modules[spec.name] = helper
    search_path = sys.path[:]
    try:
        sys.path.insert(0, str(script.parent))
        spec.loader.exec_module(helper)
        result = helper.instrument(source, destination, elf, **options)
    finally:
        sys.path[:] = search_path
    if not isinstance(result, dict):
        raise ValueError(script.name + ' must return its binding receipt object')
    return result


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
    """Default layout of named adapter files; GPU/host exceptions stay explicit."""
    return {'native/' + name: 'runtime/' + ('src/' if name.endswith('.cpp') else 'include/') + name
            for name in filenames}


TEXT_NATIVE_SOURCES = native_mirrors(
    'at1_text_bootstrap.hpp', 'at1_text_bootstrap.cpp', 'at1_text_overlay.hpp',
    'at1_text_overlay.cpp', 'at1_text_flow.hpp',
)

RU_NATIVE_SOURCES = native_mirrors(
    'at1_text_source.hpp', 'at1_text_heap.hpp', 'at1_font_raster.hpp', 'at1_font_raster.cpp', 'at1_text_renderer.hpp',
    'at1_ui_text.hpp', 'at1_ui_text.cpp', 'at1_help_layout.hpp', 'at1_story_controls.hpp', 'at1_story_controls.cpp',
    'at1_input_prompts.hpp', 'at1_input_prompts.cpp', 'at1_text_layout.hpp',
)

SYSTEM_NATIVE_SOURCES = native_mirrors(
    'at1_system_menu.hpp', 'at1_system_menu.cpp', 'at1_native_ui.hpp', 'at1_text_renderer.hpp', 'at1_ui_coordinates.hpp',
    'at1_window_ui.hpp', 'at1_pc_settings_model.hpp', 'at1_battle_numbers_source.hpp',
)
SYSTEM_NATIVE_SOURCES['native/at1_native_ui_bridge.hpp'] = 'runtime/src/gs/gpu/at1_native_ui_bridge.hpp'

NAME_NATIVE_SOURCES = native_mirrors(
    'at1_name_text.hpp', 'at1_name_text.cpp',
)

TEXTURE_LABEL_NATIVE_SOURCES = native_mirrors(
    'at1_texture_labels.hpp', 'at1_texture_labels.cpp', 'at1_ui_coordinates.hpp',
    'at1_ui_layout_data.hpp',
    'at1_battle_names.hpp', 'at1_rodin_pc_font.hpp', 'at1_battle_commands.hpp',
    'at1_native_packets.hpp', 'at1_hud_packets.hpp', 'at1_caption_transport.hpp', 'at1_utf8.hpp',
)

TEXTURE_LABEL_RECEIPT = 'at1-texture-label-instrumentation.json'
TEXTURE_LABEL_PROFILE = 'config/game-bindings/slps-25604-texture-labels.json'
TEXTURE_LABEL_TOOLS = ('tools/instrument_texture_label_units.py', 'tools/build_native_labels.py',
                       'tools/instrument_text_units.py', 'tools/artonelico_resources.py',
                       'tools/extract_texture_localization.py', TEXTURE_LABEL_PROFILE)
# Known composition helpers only. Read the bundled consumer bytes: historical
# self-contained producers must not acquire today's lazy-import dependencies.
COMPOSITION_IMPORTS = {
    'instrument_fmv_units': ('instrument_widescreen_units',),
    'instrument_scene_units': ('instrument_battle_pointer_units', 'instrument_widescreen_units'),
    'instrument_texture_label_units': ('instrument_ui_text_units', 'instrument_name_text_units', 'instrument_widescreen_units', 'instrument_hse_dma_units'),
    'instrument_hse_dma_units': ('instrument_hse_owner_units',),
    'instrument_name_text_units': ('compile_native_text_overlay', 'compile_native_ui_text', 'instrument_text_units',
                                 'instrument_recipe_pointer_units', 'instrument_widescreen_units', 'instrument_ui_text_units'),
    'instrument_ui_text_units': ('compile_native_text_overlay', 'instrument_text_units', 'game_source_bindings',
                               'instrument_battle_pointer_units', 'instrument_pointer_units', 'instrument_recipe_pointer_units', 'instrument_widescreen_units'),
    'instrument_recipe_pointer_units': ('instrument_fastboot_units', 'instrument_pointer_units', 'instrument_dialogue_pointer_units', 'instrument_widescreen_units'),
    'instrument_pointer_units': ('instrument_dialogue_pointer_units',),
    'instrument_dialogue_pointer_units': ('instrument_fastboot_units',),
    # Scene uses observer_original on unit_000A, which replays the raw observer
    # producer. The selector's recipe dependency is owned by the UI path above.
    'instrument_battle_pointer_units': ('instrument_fastboot_units', 'instrument_widescreen_units'),
    'instrument_text_units': ('compile_native_text_overlay',),
    'compile_native_ui_text': ('compile_native_text_overlay',),
    'compile_native_text_overlay': ('artonelico_resources',),
    'artonelico_resources': (),
}
TEXTURE_LABEL_DEPENDENCIES = (
    'tools/instrument_input_identity.py',
    'tools/at1_lzr.py', 'tools/compile_native_text_overlay.py', 'tools/compile_native_ui_text.py',
    'tools/instrument_ui_text_units.py', 'tools/instrument_name_text_units.py', 'tools/game_source_bindings.py',
    'config/game-bindings/slps-25604-ui.json', 'tools/instrument_recipe_pointer_units.py',
    'tools/instrument_pointer_units.py', 'tools/instrument_dialogue_pointer_units.py',
    'tools/instrument_widescreen_units.py', 'tools/instrument_battle_pointer_units.py',
    'tools/instrument_fastboot_units.py', 'tools/input_source_profiles.py',
    'tools/instrument_hse_dma_units.py', 'tools/instrument_hse_owner_units.py',
)


def composition_source_tools(roots, read):
    """Exact known import closure; read may return b'' for an absent ZIP member."""
    result = dict.fromkeys(roots)
    pending = list(result)
    for name in pending:
        stem = Path(name).stem
        if name != 'tools/' + stem + '.py' or stem not in COMPOSITION_IMPORTS:
            continue
        try:
            tree = ast.parse(read(name))
        except (SyntaxError, ValueError):
            continue
        imports = set()
        siblings = set()
        for node in ast.walk(tree):
            if isinstance(node, ast.ImportFrom):
                imports.add(node.module)
            elif isinstance(node, ast.Import):
                imports.update(alias.name for alias in node.names)
            elif (isinstance(node, ast.Call) and isinstance(node.func, ast.Attribute)
                  and node.func.attr == 'with_name' and len(node.args) == 1
                  and isinstance(node.args[0], ast.Constant)):
                siblings.add(node.args[0].value)
        dependencies = ['tools/' + module + '.py' for module in COMPOSITION_IMPORTS[stem] if module in imports]
        if stem in ('instrument_pointer_units', 'instrument_recipe_pointer_units', 'instrument_battle_pointer_units') and (
                'input_source_profiles' in imports or 'input_source_profiles.py' in siblings):
            dependencies.append('tools/input_source_profiles.py')
        if stem == 'artonelico_resources' and 'at1_lzr.py' in siblings:
            dependencies.append('tools/at1_lzr.py')
        if stem in ('instrument_ui_text_units', 'instrument_name_text_units', 'instrument_texture_label_units') and 'instrument_input_identity.py' in siblings:
            dependencies.append('tools/instrument_input_identity.py')
        if stem == 'instrument_ui_text_units' and 'game_source_bindings' in imports:
            dependencies.append('config/game-bindings/slps-25604-ui.json')
        for dependency in dependencies:
            if dependency not in result:
                result[dependency] = None
                pending.append(dependency)
    return tuple(result)

BATTLE_NATIVE_SOURCES = _INPUT_SOURCE_PROFILES.staged_sources('battle_module')


HD_NATIVE_SOURCES = {
    **{'native/' + name: 'runtime/src/gs/gpu/' + name for name in
       ('at1_hd_textures.hpp', 'at1_hd_textures.cpp', 'at1_hd_gpu.inc', 'at1_hd_xxhash.h', 'at1_dds_file.hpp', 'at1_dds.hpp')},
    'src/pcsx2_replacement_key.hpp': 'runtime/src/gs/gpu/pcsx2_replacement_key.hpp',
    'native/at1_hd_replacement_stream.hpp': 'runtime/src/gs/gpu/replacement_stream.hpp',
}
HD_SAMPLING_SOURCE = 'native/at1_hd_sampling.wgsl'
SLICE_NATIVE_SOURCES = native_mirrors(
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
)

SLICE_RECEIPTS = {'resource': 'at1-resource-instrumentation.json', 'audio': 'at1-audio-instrumentation.json'}
SLICE_FORMATS = {'resource': 'at1-resource-aot-output-v1', 'audio': 'at1-audio-native-block-v8'}
SLICE_STEMS = {'resource': 'at1_native_resources', 'audio': 'at1_native_music'}
ADX_SOURCES = ('runtime/include/ps2/audio_clock.hpp', 'runtime/include/ps2/native_lossless_game.hpp', 'runtime/src/iop/native_adx.hpp', 'runtime/src/iop/native_adx.cpp',
               'runtime/src/iop/native_lossless_music.hpp', 'runtime/src/iop/native_lossless_music.cpp',
               'runtime/src/iop/native_lossless_reader.inc',
               'runtime/src/iop/native_lossless_manifest.inc',
               'runtime/src/iop/native_music_source.hpp',
               'runtime/src/iop/native_music_source_block.hpp',
               'runtime/src/iop/native_music_replacement.hpp',
               'runtime/src/iop/native_lossless_game.cpp', 'runtime/src/iop/vendor/dr_flac.h')
GAME_DATA_NATIVE_SOURCES = native_mirrors(
    'at1_installed_rpk.hpp', 'at1_installed_stream.hpp', 'at1_game_data_layout.hpp',
    'at1_game_data_layout.cpp',
)

CURSOR_FILES = tuple('assets/cursors/at1-crystal-' + str(size) + '.rgba' for size in (32, 48, 64))


HOST_SUPPORT_HEADERS = {
    'at1_sha256.hpp': ('runtime/include/at1_model_sha256.hpp', 'runtime/src/at1_resource_package.cpp',
                       'runtime/src/at1_text_overlay.cpp', 'runtime/src/at1_widescreen.cpp'),
    'at1_camera_projection.hpp': ('runtime/include/ps2/native_video.hpp', 'runtime/include/at1_widescreen.hpp',
                                  'runtime/include/at1_ui_coordinates.hpp', 'runtime/include/at1_scene_visibility.hpp',
                                  'runtime/src/gs/gpu/gpu.hpp', 'runtime/src/gs/gpu/hwdraw.hpp'),
    'at1_ui_layout_data.hpp': ('runtime/include/at1_hud_layout.hpp', 'runtime/include/at1_window_ui.hpp',
                              'runtime/include/at1_battle_commands.hpp', 'runtime/include/at1_battle_names.hpp',
                              'runtime/src/at1_texture_labels.cpp'),
    'at1_hud_layout.hpp': ('runtime/include/at1_authored_hud.hpp', 'runtime/include/at1_hud_canvas.hpp',
                          'runtime/src/gs/gpu/at1_hud_gpu.inc'),
    'at1_window_ui.hpp': ('host/desktop_input.hpp', 'runtime/src/gs/gs.cpp', 'runtime/src/gs/gpu/gpu.hpp',
                          'runtime/include/at1_hud_canvas.hpp'),
    'at1_ui_coordinates.hpp': ('host/desktop_input.hpp', 'runtime/include/at1_window_ui.hpp', 'runtime/include/at1_native_ui.hpp',
                               'runtime/include/at1_hud_packets.hpp'),
    'at1_native_ui.hpp': ('host/desktop_input.hpp', 'runtime/include/at1_window_ui.hpp', 'runtime/include/at1_text_renderer.hpp'),
    'at1_text_renderer.hpp': ('runtime/src/at1_ui_text.cpp', 'runtime/src/at1_system_menu.cpp'),
    'at1_hud_packets.hpp': ('runtime/include/at1_native_packets.hpp', 'runtime/src/at1_widescreen.cpp'),
    'at1_hud_canvas.hpp': ('runtime/src/gs/gpu/gpu.cpp',),
    'at1_ui_canvas.hpp': ('runtime/include/at1_hud_canvas.hpp', 'runtime/src/gs/gpu/at1_hud_gpu.inc'),
    'at1_hud_bridge.hpp': ('runtime/src/gs/gpu/gpu.cpp',),
    'at1_resource_selection.hpp': ('runtime/src/at1_text_bootstrap.cpp', 'runtime/src/gs/gpu/at1_hd_textures.cpp', 'runtime/src/iop/native_lossless_game.cpp'),
    'at1_font_profiles.hpp': ('runtime/src/at1_text_bootstrap.cpp', 'runtime/src/at1_system_menu.cpp', 'host/window.cpp'),
    'at1_input_events.hpp': ('host/input_dispatcher.hpp', 'runtime/include/ps2/system.hpp'),
    'at1_input_lifecycle.hpp': ('host/at1_host_input.hpp',),
    'at1_utf8.hpp': ('host/quickmenu.cpp', 'runtime/src/at1_texture_labels.cpp', 'runtime/src/at1_text_overlay.cpp', 'runtime/include/at1_resource_selection.hpp'),
    'at1_battle_text.hpp': ('runtime/src/at1_texture_labels.cpp',),
    'at1_battle_numbers.hpp': ('runtime/src/at1_widescreen.cpp', 'runtime/src/gs/gpu/gpu.cpp'),
    'at1_named_text.hpp': ('runtime/include/at1_battle_text.hpp', 'runtime/include/at1_pc_settings_text.hpp'),
    'at1_pc_settings_text.hpp': ('runtime/include/at1_pc_settings_model.hpp',
                                 'runtime/src/at1_system_menu.cpp', 'host/window.cpp'),
    'at1_battle_glyphs.hpp': ('runtime/src/at1_texture_labels.cpp', 'runtime/src/gs/gpu/gpu.cpp'),
    'at1_battle_materials.hpp': ('runtime/src/at1_texture_labels.cpp', 'runtime/src/at1_native_resources.cpp',
                                 'runtime/src/gs/gpu/gpu.cpp'),
}


def includes_native_header(source: bytes, name: str) -> bool:
    source = re.sub(rb'/\*.*?\*/', b'', source, flags=re.S)
    return bool(re.search(rb'(?m)^[ \t]*#[ \t]*include[ \t]*[<"](?:[^>"\r\n]*/)?'
                          + re.escape(name.encode()) + rb'[>"]', source))


def host_support_sources(runtime: Path, bound: dict | None = None, canonical: dict | None = None) -> dict:
    """Shared host headers do not activate optional game UI or desktop hooks."""
    selected = {}
    for name, consumers in HOST_SUPPORT_HEADERS.items():
        public, staged = 'native/' + name, 'runtime/include/' + name
        path = runtime / staged
        if (path.exists() or path.is_symlink() or staged in (bound or {}) or public in (canonical or {})
                or any((runtime / consumer).is_file() and
                       includes_native_header((runtime / consumer).read_bytes(), name) for consumer in consumers)):
            selected[public] = staged
    return selected


def native_profile_sources() -> dict:
    """Canonical modules required by the supported native PC build profile."""
    return {
        **TEXT_NATIVE_SOURCES, **RU_NATIVE_SOURCES, **SYSTEM_NATIVE_SOURCES,
        **NAME_NATIVE_SOURCES, **HD_NATIVE_SOURCES, **TEXTURE_LABEL_NATIVE_SOURCES,
        **BATTLE_NATIVE_SOURCES, **GAME_DATA_NATIVE_SOURCES, **SLICE_NATIVE_SOURCES,
        **native_mirrors('at1_fmv_subtitles.hpp', 'at1_save_phase_art.hpp'),
        **native_mirrors('at1_widescreen.cpp', 'at1_widescreen.hpp', 'at1_scene_lists.hpp', 'at1_geometry.hpp'),
        **{'native/' + name: 'runtime/include/' + name for name in HOST_SUPPORT_HEADERS},
        'native/at1_player_settings.hpp': 'host/at1_player_settings.hpp',
    }


def validate_native_sources(runtime: Path, *, ui_text_hooks: bool = False,
                            name_text_hooks: bool = False, battle_pointer_hooks: bool = False,
                            texture_label_hooks: bool = False) -> dict:
    """Validate selected unit-test groups or the complete production profile."""
    complete = ui_text_hooks and name_text_hooks and battle_pointer_hooks and texture_label_hooks
    names = name_text_hooks or any((runtime / name).exists() or (runtime / name).is_symlink()
                                   for name in NAME_NATIVE_SOURCES.values())
    ru = ui_text_hooks or names or any((runtime / name).exists() or (runtime / name).is_symlink()
                                      for name in RU_NATIVE_SOURCES.values()
                                      if Path(name).name not in HOST_SUPPORT_HEADERS)
    labels = texture_label_hooks or any((runtime / name).exists() or (runtime / name).is_symlink()
                                        for name in TEXTURE_LABEL_NATIVE_SOURCES.values()
                                        if Path(name).name not in HOST_SUPPORT_HEADERS)
    cmake = runtime / 'CMakeLists.txt'
    cmake_source = cmake.read_text() if cmake.is_file() else ''
    if 'runtime/src/at1_game_data_pak.cpp' in cmake_source:
        raise ValueError('retired AT1PAK runtime consumer; use component game-data sources')
    component_cmake = 'runtime/src/at1_game_data_layout.cpp' in cmake_source
    labels = labels or 'runtime/src/at1_texture_labels.cpp' in cmake_source
    system_source = runtime / 'runtime/src/system.cpp'
    labels = labels or (system_source.is_file() and 'at1_texture_labels' in system_source.read_text())
    system = (ui_text_hooks or labels or 'runtime/src/at1_system_menu.cpp' in cmake_source
              or any((runtime / name).exists() or (runtime / name).is_symlink()
                     for name in SYSTEM_NATIVE_SOURCES.values() if Path(name).name not in HOST_SUPPORT_HEADERS))
    hd = complete or any((runtime / name).exists() or (runtime / name).is_symlink()
             for name in HD_NATIVE_SOURCES.values() if '/at1_hd_' in name)
    battle = battle_pointer_hooks or any((runtime / name).exists() or (runtime / name).is_symlink()
                                         for name in BATTLE_NATIVE_SOURCES.values())
    game_data = (complete or component_cmake or (runtime / 'host/game_data_boot.hpp').is_file()
                 or any((runtime / name).exists() or (runtime / name).is_symlink()
                        for name in GAME_DATA_NATIVE_SOURCES.values()))
    settings = complete or any((runtime / name).exists() or (runtime / name).is_symlink()
                   for name in ('host/at1_player_settings.hpp', 'host/settings.hpp'))
    slices = complete or any((runtime / name).exists() or (runtime / name).is_symlink()
                 for name in SLICE_NATIVE_SOURCES.values())
    host_support = host_support_sources(runtime)
    if not (ru or system or hd or battle or game_data or settings or slices or host_support):
        return {}
    project = Path(__file__).resolve().parents[1]
    result = {}
    sources = {**host_support, **({**TEXT_NATIVE_SOURCES, **RU_NATIVE_SOURCES} if ru else {}),
               **(SYSTEM_NATIVE_SOURCES if system else {}),
               **(NAME_NATIVE_SOURCES if names else {}), **(HD_NATIVE_SOURCES if hd else {}),
               **(TEXTURE_LABEL_NATIVE_SOURCES if labels else {}),
               **(BATTLE_NATIVE_SOURCES if battle else {}),
               **(GAME_DATA_NATIVE_SOURCES if game_data else {}),
               **(SLICE_NATIVE_SOURCES if slices else {}),
               **({'native/at1_player_settings.hpp': 'host/at1_player_settings.hpp'} if settings else {})}
    if complete:
        sources = native_profile_sources()
    if 'native/at1_ui_layout_data.hpp' in sources:
        ui_layout_tools().check_generated(project, runtime)
    for public, staged in sources.items():
        canonical, path = project / public, runtime / staged
        for candidate in (canonical, path):
            if not candidate.is_file() or any(p.is_symlink() for p in (candidate, *candidate.parents)):
                raise ValueError('canonical native/runtime source missing or symlink: ' + str(candidate))
        result[public] = digest(canonical)
        if digest(path) != result[public]:
            raise ValueError('canonical native/runtime source mismatch: ' + staged)
    if system and 'runtime/src/at1_system_menu.cpp' not in cmake_source:
        raise ValueError('native System source absent from runtime CMake consumer')
    if labels and 'runtime/src/at1_texture_labels.cpp' not in cmake_source:
        raise ValueError('native texture-label source absent from runtime CMake consumer')
    if slices:
        resource_profile(project).validate_manifest(project)
        for name in (*SLICE_NATIVE_SOURCES.values(), *ADX_SOURCES):
            path = runtime / name
            if not path.is_file() or path.is_symlink():
                raise ValueError('native slice runtime source missing: ' + name)
            if name.endswith('.cpp') and name not in cmake_source:
                raise ValueError('native slice source absent from runtime CMake: ' + name)
    if game_data:
        if not component_cmake:
            raise ValueError('native component game-data source absent from runtime CMake consumer')
        for name in ('host/game_data_boot.hpp', 'runtime/src/disc.cpp', 'runtime/include/ps2/disc.hpp'):
            if not (runtime / name).is_file() or (runtime / name).is_symlink():
                raise ValueError('native game-data consumer missing: ' + name)

    if hd:
        fragment = project / HD_SAMPLING_SOURCE
        if not fragment.is_file() or any(p.is_symlink() for p in (fragment, *fragment.parents)):
            raise ValueError('canonical native HD sampling source missing or symlink')
        code = fragment.read_bytes().strip()
        shader = runtime / 'runtime/src/gs/gpu/hwdraw.wgsl'
        if not code or not shader.is_file() or shader.is_symlink() or shader.read_bytes().count(code) != 1:
            raise ValueError('canonical native HD sampling/runtime shader mismatch')
        if 'runtime/src/gs/gpu/at1_hd_textures.cpp' not in cmake_source:
            raise ValueError('native HD source absent from runtime CMake consumer')
        result[HD_SAMPLING_SOURCE] = digest(fragment)
    return result


def validate_pointer_sources(runtime: Path, transformed: dict, *, mode: str = 'pointer') -> dict:
    """Do not bind current project helpers while compiling stale staged copies."""
    sources = transformed.get('adapter_sources', {})
    if mode not in ('pointer', 'recipe_pointer', 'menu_keyboard'):
        raise ValueError('unknown pointer adapter profile: ' + mode)
    if mode == 'recipe_pointer':
        if transformed.get('format') != 'at1-recipe-pointer-output-v1' or transformed.get('desktop_modal') is not True:
            raise ValueError('recipe desktop adapter profile drift')
        expected = RECIPE_DESKTOP_NATIVE_SOURCES
    else:
        expected = DESKTOP_NATIVE_SOURCES if transformed.get('desktop_modal') else POINTER_NATIVE_SOURCES
    if set(sources) != set(expected):
        raise ValueError('pointer adapter source binding set drift')
    for public, staged in expected.items():
        path = runtime / staged
        if not path.is_file() or path.is_symlink() or digest(path) != sources[public]:
            raise ValueError('pointer staged adapter source binding drift: ' + staged)
    return {staged: sources[public] for public, staged in expected.items()}


def resource_profile(project: Path | None = None):
    """Load the reviewed resource generator used by build and export gates."""
    project = project or Path(__file__).resolve().parents[1]
    script = project / 'tools/resource_profile.py'
    spec = importlib.util.spec_from_file_location('_at1_build_resource_profile', script)
    helper = importlib.util.module_from_spec(spec)
    search_path = sys.path[:]
    try:
        sys.path.insert(0, str(script.parent))
        spec.loader.exec_module(helper)
    finally:
        sys.path[:] = search_path
    return helper


def resource_manifest_binding(project: Path | None = None) -> dict:
    project = project or Path(__file__).resolve().parents[1]
    helper = resource_profile(project)
    profile = helper.load_profile(project / 'config/native-resource-profile.json')
    return {'format': 'at1-resource-manifest-v1', 'profile': profile,
            'package': helper.selected_package(project, profile),
            'sources': helper.validate_manifest(project)}


UI_PROFILE_SOURCE = 'config/game-bindings/slps-25604-ui.json'
UI_PROFILE_VALIDATOR = 'tools/game_source_bindings.py'


def ui_profile_validator():
    # Parse archive/project data with this builder's reviewed validator, never
    # by executing a Python member supplied inside an archive.
    name = '_at1_build_ui_bindings'
    spec = importlib.util.spec_from_file_location(name, Path(__file__).with_name('game_source_bindings.py'))
    helper = importlib.util.module_from_spec(spec)
    previous = sys.modules.get(name)
    sys.modules[name] = helper
    try:
        spec.loader.exec_module(helper)
    finally:
        if previous is None:
            sys.modules.pop(name, None)
        else:
            sys.modules[name] = previous
    return helper


def ui_source_profile(project: Path | None = None) -> dict:
    project = project or Path(__file__).resolve().parents[1]
    for name in (UI_PROFILE_SOURCE, UI_PROFILE_VALIDATOR):
        path = project / name
        if not path.is_file() or any(p.is_symlink() for p in (path, *path.parents)):
            raise ValueError('UI source profile missing/symlink: ' + name)
    profile = ui_profile_validator().load_profile(project / UI_PROFILE_SOURCE)
    return {'id': profile.name, 'sha256': profile.profile_sha256,
            'path': UI_PROFILE_SOURCE, 'validator_sha256': digest(project / UI_PROFILE_VALIDATOR)}


def validate_ui_profile_receipt(generated: Path, native: dict, project: Path | None = None) -> dict:
    """Keep data/validator identity attached to the real UI transform consumer."""
    hooks = native.get('ui_text_hooks')
    if hooks is None:
        return {}
    project = project or Path(__file__).resolve().parents[1]
    expected = ui_source_profile(project)
    path = generated / 'at1-ui-instrumentation.json'
    if (path.is_symlink() or not path.is_file() or
            file_binding(path) != {k: v for k, v in hooks.get('receipt', {}).items() if k != 'path'}):
        raise ValueError('UI source profile generated receipt drift')
    record = json.loads(path.read_text())
    if (hooks.get('source_profile') != expected or record.get('source_profile') != expected or
            record.get('input', {}).get('profile_id') != expected['id'] or
            record.get('input', {}).get('profile_sha256') != expected['sha256']):
        raise ValueError('UI source profile/validator binding drift')
    return {'profile': expected, 'sources': {
        name: file_binding(project / name) for name in (UI_PROFILE_SOURCE, UI_PROFILE_VALIDATOR)}}


def authored_transition_units(previous: dict, units: dict) -> dict:
    updated = previous.copy()
    for name, change in units.items():
        if (not isinstance(change, dict) or not re.fullmatch(r'unit_[0-9A-F]{4}\.cpp', name) or name not in previous
                or change.get('before') != previous[name] or not isinstance(change.get('after'), str)
                or not re.fullmatch(r'[0-9a-f]{64}', change['after']) or change['after'] == previous[name]):
            raise ValueError('authored effect predecessor unit drift: '+name)
        updated[name] = change['after']
    return updated


def authored_instrumenter(mode='authored_effect'):
    script = hook_script(mode)
    spec = importlib.util.spec_from_file_location('_at1_receipt_' + mode, script)
    if not spec or not spec.loader:
        raise ValueError('missing authored instrumenter: '+mode)
    helper = importlib.util.module_from_spec(spec)
    search_path = sys.path[:]
    try:
        sys.path.insert(0, str(script.parent))
        spec.loader.exec_module(helper)
    finally:
        sys.path[:] = search_path
    return helper


def qualify_authored_transition(generated: Path, native: dict, previous: dict, project: Path, *,
                                 mode='authored_effect') -> tuple[dict, dict]:
    """Authenticate the selected authored slice as an actual link in the AOT chain."""
    helper = authored_instrumenter(mode)
    private = native.get('build_profile') == 'at1-private-authored-effects-v1'
    result, format_id = helper.RESULT, helper.FORMAT
    hooks = native.get(mode+'_hooks')
    path = generated / result
    if (not isinstance(hooks, dict) or (not private and
            (mode != 'authored_effect' or native.get('build_profile') != 'at1-native-pc-v1'))):
        raise ValueError('authored effect missing producer or invalid build profile')
    script = project / ('tools/instrument_'+mode+'_units.py')
    for p, key in ((script, 'script'), (path, 'receipt')):
        if p.is_symlink() or not p.is_file() or {k:v for k,v in hooks.get(key, {}).items() if k!='path'} != file_binding(p):
            raise ValueError('authored effect selected '+key+' binding drift')
    binding = generated / (mode+'-hooks-binding.json')
    if binding.is_symlink() or not binding.is_file() or {k:v for k,v in hooks.get('binding', {}).items() if k!='path'} != file_binding(binding):
        raise ValueError('authored effect selected input binding drift')
    record = json.loads(path.read_text())
    units = record.get('units')
    if (record != json.loads(binding.read_text()) or record.get('format') != format_id
            or record.get('elf_sha256') != native.get('elf_sha256') or not isinstance(units, dict) or not units):
        raise ValueError('authored effect format/ELF/unit binding drift')
    if mode == 'authored_effect':
        selected = helper.QUALIFICATION if private else helper.PRODUCTION
        if record.get('slice') != selected or set(units) != helper.units_for(selected):
            raise ValueError('authored effect selected slice drift')
        asset_script = project / 'tools/instrument_effect_asset_units.py'
        if hooks.get('asset_instrumenter') != file_binding(asset_script):
            raise ValueError('authored effect asset instrumenter binding drift')
    raw = hooks.get('raw_inputs', {}).get('generated_files', {})
    if {n:b.get('sha256') for n,b in raw.items()} != {n:h for n,h in previous.items() if Path(n).suffix in CPP_SUFFIXES}:
        raise ValueError('authored effect predecessor inventory drift')
    updated = authored_transition_units(previous, units)
    updated[path.name] = digest(path)
    return updated, {'script':file_binding(script),'receipt':file_binding(path),'units':units}


def validate_slice_receipts(generated: Path, runtime: Path, native: dict, project: Path | None = None) -> dict:
    """Authenticate the selected tree, not a sidecar from an earlier stage.

    Resource then native-pair audio precede the selected authored effect slice
    and the LAST texture-label stage.
    Each input authenticates the preceding output including its receipt.
    This is also the exporter gate; no compiler/game execution is involved.
    """
    project = project or Path(__file__).resolve().parents[1]
    canonical = native.get('canonical_native_sources', {})
    enabled = any(n in canonical for n in SLICE_NATIVE_SOURCES)
    if not enabled:
        if any(mode+'_hooks' in native or (generated/name).exists() for mode,name in SLICE_RECEIPTS.items()):
            raise ValueError('native slice producer without canonical sources')
        return {}
    if native.get('resource_manifest') != resource_manifest_binding(project):
        raise ValueError('native slice selected resource manifest drift')
    result, previous = {}, None
    for mode, filename in SLICE_RECEIPTS.items():
        hooks = native.get(mode+'_hooks')
        if not isinstance(hooks, dict):
            raise ValueError('native slice missing producer receipt: '+mode)
        script = project / ('tools/instrument_'+mode+'_units.py')
        if {k:v for k,v in hooks.get('script', {}).items() if k!='path'} != file_binding(script):
            raise ValueError('native slice stale instrumenter: '+mode)
        path = generated / filename
        if path.is_symlink() or not path.is_file() or {k:v for k,v in hooks.get('receipt', {}).items() if k!='path'} != file_binding(path):
            raise ValueError('native slice missing/tampered generated receipt: '+mode)
        record = json.loads(path.read_text())
        if (record.get('format') != SLICE_FORMATS[mode] or record.get('instrumenter_sha256') != digest(script)
                or record.get('input', {}).get('elf_sha256') != native.get('elf_sha256')):
            raise ValueError('native slice receipt format/ELF/instrumenter drift: '+mode)
        adapters = {'native/'+SLICE_STEMS[mode]+ext: canonical.get('native/'+SLICE_STEMS[mode]+ext)
                    for ext in ('.hpp', '.cpp')}
        if mode=='audio':
            for name in ('at1_audio_contract.hpp','at1_audio_codec.hpp','at1_audio_trace.hpp','at1_audio_loop_contract.hpp','at1_audio_guest_read.inc','at1_audio_trace.inc',
                         'at1_audio_replacement.inc','at1_audio_loop.inc','at1_audio_adx.inc'):
                adapters['native/'+name] = canonical.get('native/'+name)
        if mode=='resource':
            adapters = resource_profile(project).adapter_sources(project)
        if record.get('adapter_sources') != adapters or None in adapters.values():
            raise ValueError('native slice adapter source drift: '+mode)
        for name, value in adapters.items():
            if digest(project/name) != value:
                raise ValueError('native slice canonical source drift: '+name)
            if name in SLICE_NATIVE_SOURCES and canonical.get(name) != value:
                raise ValueError('native slice canonical receipt drift: '+name)
            if name in SLICE_NATIVE_SOURCES and digest(runtime/SLICE_NATIVE_SOURCES[name]) != value:
                raise ValueError('native slice staged source drift: '+name)
        inputs, outputs = record.get('input', {}).get('files', {}), record.get('files', {})
        if not inputs or set(inputs)!=set(outputs):
            raise ValueError('native slice generated inventory drift: '+mode)
        raw = hooks.get('raw_inputs', {}).get('generated_files', {})
        if {n:b.get('sha256') for n,b in raw.items()} != {n:h for n,h in inputs.items() if Path(n).suffix in CPP_SUFFIXES}:
            raise ValueError('native slice raw input receipt drift: '+mode)
        if previous is not None and inputs!=previous:
            raise ValueError('native slice transform chain drift: '+mode)
        previous = {**outputs, filename: digest(path)}
        result[mode] = {'script': file_binding(script), 'receipt': file_binding(path), 'adapter_sources': adapters}
    if ('authored_effect_hooks' in native or (generated/'at1-authored-effect-instrumentation.json').exists()
            or native.get('build_profile') in ('at1-native-pc-v1', 'at1-private-authored-effects-v1')):
        if previous is None:
            raise ValueError('authored effect has no authenticated predecessor')
        previous, result['authored_effect'] = qualify_authored_transition(generated,native,previous,project)
    model_present = ('native_model_author_hooks' in native or
                     (generated/'at1-native_model_author-instrumentation.json').exists())
    if model_present or native.get('qualify_native_models'):
        if previous is None or 'authored_effect' not in result or native.get('qualify_native_models') is not True:
            raise ValueError('HiP author requires the explicit private Shadow profile and predecessor')
        previous, result['native_model_author'] = qualify_authored_transition(
            generated,native,previous,project,mode='native_model_author')
    if ('scene_geometry_hooks' in native or (generated/'at1-scene_geometry-instrumentation.json').exists()
            or native.get('qualify_scene_geometry')):
        if previous is None or 'authored_effect' not in result or native.get('qualify_scene_geometry') is not True:
            raise ValueError('scene geometry requires the exact private authored-effects predecessor')
        previous, result['scene_geometry'] = qualify_authored_transition(
            generated,native,previous,project,mode='scene_geometry')
    if 'texture_label_hooks' in native:
        validate_texture_label_receipt(generated, runtime, native, project)
        path = generated / TEXTURE_LABEL_RECEIPT
        record = json.loads(path.read_text())
        if record['input']['files'] != previous:
            raise ValueError('native slice transform chain drift: texture_label')
        previous = {**record['files'], TEXTURE_LABEL_RECEIPT: digest(path)}
    expected = dict(previous)
    for key, hooks in native.items():
        if key.endswith('_hooks') and isinstance(hooks, dict) and 'binding' in hooks:
            path = generated / Path(hooks['binding']['path']).name
            if path.is_symlink() or {k:v for k,v in hooks['binding'].items() if k!='path'} != file_binding(path):
                raise ValueError('native slice final binding sidecar drift: '+key)
            expected[path.name] = digest(path)
    actual = {}
    for path in generated.iterdir():
        if path.is_symlink() or not path.is_file():
            raise ValueError('native slice nonregular generated payload')
        actual[path.name] = digest(path)
    same_binding(actual, expected, 'native slice selected generated tree')
    for name in ADX_SOURCES:
        result.setdefault('decoder_sources', {})[name] = file_binding(runtime/name)
    return {'format': 'at1-native-slices-v1', **result}


def texture_label_tools() -> tuple:
    """All source dependencies of the mandatory native label producer."""
    return (*TEXTURE_LABEL_TOOLS, *TEXTURE_LABEL_DEPENDENCIES)


def texture_label_source_files(project: Path) -> dict:
    def read(name):
        path = project / name
        if not path.is_file() or any(p.is_symlink() for p in (path, *path.parents)):
            raise ValueError('texture-label source missing/symlink: ' + name)
        return path.read_bytes()
    result = {}
    for name in texture_label_tools():
        path = project / name
        read(name)
        result[name] = file_binding(path)
    profile = json.loads((project / TEXTURE_LABEL_PROFILE).read_text())
    if profile.get('format') != 'at1-texture-label-binding-v1':
        raise ValueError('texture-label source profile format drift')
    return result


def valid_texture_label_hooks(record):
    return record.get('format') == 'at1-texture-label-unit-output-v2' and record.get('hooks') == {
        '00118B58': 'unit_0006.cpp', '00116690': 'unit_0005.cpp', '00114A04': 'unit_0005.cpp',
        '001069D0': 'unit_0001.cpp', '001068C0': 'unit_0001.cpp', '00106A90': 'unit_0001.cpp',
        '00106BF4': 'unit_0001.cpp', '00106320': 'unit_0001.cpp',
        '00106A4C': 'unit_0001.cpp', '00106BAC': 'unit_0001.cpp',
    }


def validate_texture_label_receipt(generated: Path, runtime: Path, native: dict,
                                   project: Path | None = None) -> dict:
    """Optional AOT producer; staging the cold-state module does not enable it."""
    project = project or Path(__file__).resolve().parents[1]
    path = generated / TEXTURE_LABEL_RECEIPT
    hooks = native.get('texture_label_hooks')
    if hooks is None:
        if path.exists() or path.is_symlink():
            raise ValueError('texture-label generated receipt without producer metadata')
        return {}
    if not isinstance(hooks, dict) or not {'text_hooks', 'ui_text_hooks', 'name_text_hooks'} <= native.keys():
        raise ValueError('texture-label producer requires text/UI/name producer metadata')
    sources = texture_label_source_files(project)
    if hooks.get('source_files') != sources:
        raise ValueError('texture-label producer source inventory drift')
    script = sources['tools/instrument_texture_label_units.py']
    same_binding({k: v for k, v in hooks.get('script', {}).items() if k != 'path'}, script,
                 'texture-label instrumenter')
    if path.is_symlink() or not path.is_file():
        raise ValueError('texture-label generated receipt missing/symlink')
    same_binding({k: v for k, v in hooks.get('receipt', {}).items() if k != 'path'}, file_binding(path),
                 'texture-label generated receipt')
    record = json.loads(path.read_text())
    profile = json.loads((project / TEXTURE_LABEL_PROFILE).read_text())
    if (not valid_texture_label_hooks(record)
            or record.get('instrumenter_sha256') != script['sha256']
            or record.get('profile_sha256') != sources[TEXTURE_LABEL_PROFILE]['sha256']
            or record.get('input', {}).get('profile_sha256') != sources[TEXTURE_LABEL_PROFILE]['sha256']
            or record.get('input', {}).get('elf_sha256') != native.get('elf_sha256')
            or native.get('elf_sha256') != profile.get('elf_sha256')):
        raise ValueError('texture-label producer format/profile/ELF/hooks drift')
    mappings = {**TEXTURE_LABEL_NATIVE_SOURCES, 'native/at1_native_ui.hpp': 'runtime/include/at1_native_ui.hpp'}
    canonical = native.get('canonical_native_sources', {})
    expected = {name: canonical.get(name) for name in mappings}
    staged = {mirror: expected[name] for name, mirror in mappings.items()}
    if None in expected.values() or record.get('module_sources') != expected or hooks.get('staged_module_sources') != staged:
        raise ValueError('texture-label producer module inventory drift')
    for name, mirror in mappings.items():
        for source in (project / name, runtime / mirror):
            if not source.is_file() or source.is_symlink() or digest(source) != expected[name]:
                raise ValueError('texture-label canonical/runtime source drift: ' + name)
    inputs, outputs = record.get('input', {}).get('files', {}), record.get('files', {})
    if not inputs or set(inputs) != set(outputs):
        raise ValueError('texture-label generated inventory drift')
    raw = hooks.get('raw_inputs', {}).get('generated_files', {})
    if {n: b.get('sha256') for n, b in raw.items()} != {n: h for n, h in inputs.items() if Path(n).suffix in CPP_SUFFIXES}:
        raise ValueError('texture-label raw input receipt drift')
    expected_files = {**outputs, TEXTURE_LABEL_RECEIPT: digest(path)}
    for key, owner in native.items():
        if key.endswith('_hooks') and isinstance(owner, dict) and 'binding' in owner:
            sidecar = generated / Path(owner['binding']['path']).name
            if sidecar.is_symlink() or not sidecar.is_file():
                raise ValueError('texture-label final binding sidecar missing/symlink')
            same_binding(file_binding(sidecar), {k: v for k, v in owner['binding'].items() if k != 'path'},
                         'texture-label final binding sidecar')
            expected_files[sidecar.name] = digest(sidecar)
    actual = {}
    for member in generated.iterdir():
        if not member.is_file() or member.is_symlink():
            raise ValueError('texture-label nonregular generated payload')
        actual[member.name] = digest(member)
    same_binding(actual, expected_files, 'texture-label selected generated tree')
    return {'script': script, 'receipt': file_binding(path), 'source_files': sources,
            'staged_module_sources': staged}


def bootstrap_entries(path: Path) -> dict[str, int]:
    data = path.read_bytes()
    if data[:7] != b'\x7fELF\x01\x01\x01' or len(data) < 52:
        raise ValueError('not a little-endian ELF32')
    shoff = struct.unpack_from('<I', data, 32)[0]
    width, count, strings_index = struct.unpack_from('<HHH', data, 46)
    if width < 40 or strings_index >= count or shoff + width * count > len(data):
        raise ValueError('invalid ELF section table')
    string_header = shoff + width * strings_index
    strings_at, strings_length = struct.unpack_from('<II', data, string_header + 16)
    if strings_at + strings_length > len(data):
        raise ValueError('invalid ELF section name table')
    strings = data[strings_at:strings_at + strings_length]
    result = {}
    for index in range(count):
        entry = shoff + index * width
        name_at, kind, flags, address, offset, size = struct.unpack_from('<6I', data, entry)
        if name_at >= len(strings):
            raise ValueError('invalid section name')
        name = strings[name_at:].split(b'\0', 1)[0].decode('ascii')
        # .vutext is executable too, but it is VU ISA, not EE MIPS. Do not seed it.
        if name in ['.init', '.fini'] and kind == 1 and flags & 4 and size:
            if offset + size > len(data) or address % 4:
                raise ValueError('invalid bootstrap code section')
            result[name] = address
    return result


def retail_aot_args(elf_sha256: str) -> tuple[str, ...]:
    # The battle switch loads 51 absolute addresses from .rodata, rather than
    # jumping to inline stubs. Scope stronger entry discovery to this exact ELF.
    if elf_sha256 == '2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15':
        return ('--indexed-jump-table', '26c3c8')
    return ()


def winpath(path: Path) -> str:
    return subprocess.check_output(['wslpath', '-w', str(path.resolve())], text=True).strip().replace('\\', '/')


def mapped_windows_command(build: Path, commands: list[list[str]]) -> list[str]:
    """Keep configure/build on one owned pushd mapping for their whole sequence."""
    if not commands or any(not command for command in commands):
        raise ValueError('empty mapped Windows command sequence')
    build_unc = winpath(build).replace('/', '\\')
    for value in [build_unc] + [item for command in commands for item in command]:
        if any(c in value for c in ' \t"&|<>^!()'):
            raise ValueError('mapped Windows build requires workspace paths without shell metacharacters')
    shell_command = ('pushd ' + build_unc + ' && (' + ' && '.join(' '.join(command) for command in commands)
                     + ') & set AT_BUILD_RC=!errorlevel! & popd & exit /b !AT_BUILD_RC!')
    return ['/mnt/c/Windows/System32/cmd.exe', '/d', '/v:on', '/c', shell_command]


def source_identity(runtime: Path, binding_path: Path | None) -> dict:
    """Bind the complete current source tree; partial patch receipts are retired."""
    helper = source_tree_binding()
    if binding_path is not None:
        return helper.validate(runtime, binding_path)
    changed = subprocess.check_output(['git', '-C', str(runtime), 'status', '--porcelain', '--untracked-files=all', '--', '.'])
    if changed:
        raise ValueError('runtime source is modified; supply its explicit reviewed --source-binding')
    return helper.validate(runtime, helper.capture(runtime))


def source_tree_binding():
    script = Path(__file__).with_name('source_tree_binding.py')
    spec = importlib.util.spec_from_file_location('_at1_source_tree_binding', script)
    helper = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(helper)
    return helper


CPP_SUFFIXES = {'.cpp', '.cc', '.cxx', '.h', '.hh', '.hpp', '.hxx', '.inc', '.inl'}
WINDOWS_TARGET = 'x86_64-w64-windows-gnu'


def file_binding(path: Path) -> dict:
    return {'size': path.stat().st_size, 'sha256': digest(path)}


def same_binding(actual: dict, expected: dict, label: str) -> None:
    if actual != expected:
        missing, extra = sorted(set(expected) - set(actual)), sorted(set(actual) - set(expected))
        changed = sorted(k for k in set(actual) & set(expected) if actual[k] != expected[k])
        raise ValueError(f'{label} drift (missing={missing}, extra={extra}, changed={changed})')


def validate_transform_inputs(receipt: dict, runtime: Path) -> None:
    """Recheck executed transforms and retained evidence before publication.

    Binding only the final C++ misses edited scripts, intermediate source and
    sidecars, making the published receipt describe a build that did not run.
    The final generated tree is checked separately by the compiler-input gate.
    """
    for key, record in receipt.items():
        if not key.endswith('_hooks') or not isinstance(record, dict) or 'script' not in record:
            continue
        mode = key.removesuffix('_hooks')
        try:
            for field in ('script', 'interpreter', 'binding', 'receipt'):
                if field not in record:
                    continue
                bound = record[field]
                actual = file_binding(Path(bound['path']))
                same_binding(actual, {k: v for k, v in bound.items() if k != 'path'}, field)
            same_binding(game_inputs(Path(record['raw_generated']), runtime), record['raw_inputs'],
                         'intermediate generated input')
        except (OSError, KeyError, TypeError, ValueError) as error:
            raise RuntimeError(f'{mode} transform inputs changed during native compilation: {error}') from error


# Each fresh generation stage preserves most large C++ units. Reuse only
# the scan result keyed by its current SHA, never a path/mtime or a cached
# file binding. Receipts still rehash each input on every validation pass.
_DIRECTIVE_CACHE: dict[str, tuple[str, ...]] = {}
_DIRECTIVE_CACHE_LIMIT = 4096


def _scan_include_directives(data: bytes) -> tuple[str, ...]:
    text = data.decode('utf-8').replace('\\\n', '')
    text = re.sub(r'/\*.*?\*/|//[^\n]*', '', text, flags=re.S)
    return tuple(re.findall(r'^\s*#\s*include\s+([^\n]+)', text, flags=re.M))


def _include_directives(data: bytes, sha256: str) -> tuple[str, ...]:
    found = _DIRECTIVE_CACHE.get(sha256)
    if found is None:
        found = _scan_include_directives(data)
        if len(_DIRECTIVE_CACHE) >= _DIRECTIVE_CACHE_LIMIT:
            _DIRECTIVE_CACHE.pop(next(iter(_DIRECTIVE_CACHE)))
        _DIRECTIVE_CACHE[sha256] = found
    return found


def game_inputs(generated: Path, runtime: Path, original_source: dict | None = None) -> dict:
    """Bind generated files and only their local transitive include closure.

    Historical unmodified headers come from Git, NEVER from today's worktree.
    A historical modified header is readable only if its bytes still match the
    original receipt. No SDK walk, assets, or unrelated runtime source hashing.
    """
    if not generated.is_dir():
        raise ValueError('missing generated input directory: ' + str(generated))
    files = {p.relative_to(generated).as_posix(): p for p in generated.rglob('*')
             if p.is_file() and p.suffix in CPP_SUFFIXES}
    if not any('/' not in name and name.endswith('.cpp') for name in files):
        raise ValueError('missing generated C++ sources: ' + str(generated))
    generated_root = generated.resolve()
    for name, path in files.items():
        if path.is_symlink() or not path.resolve().is_relative_to(generated_root):
            raise ValueError('generated input escapes its directory: ' + name)
    generated_binding = {}
    revision, modified, prefix = None, {}, ''
    if original_source is not None:
        prefix = original_source.get('root_prefix', '')
        if (not isinstance(prefix, str) or (prefix and
                (prefix.startswith('/') or '\\' in prefix or ':' in prefix or
                 any(part in ('', '.', '..') for part in prefix.split('/'))))):
            raise ValueError('invalid original runtime root prefix')
        revision = original_source.get('revision', '')
        modified = original_source.get('modified_files')
        if not re.fullmatch(r'[0-9a-f]{40}', revision) or not isinstance(modified, dict):
            raise ValueError('missing original runtime source revision/modified_files binding')
        try:
            subprocess.check_output(['git', '-C', str(runtime), 'cat-file', '-e', revision + '^{commit}'],
                                    stderr=subprocess.DEVNULL)
        except subprocess.CalledProcessError as error:
            raise ValueError('missing original runtime Git base: ' + revision) from error
    contents = {}

    def read_runtime(name):
        if name not in contents:
            path = runtime / name
            if revision is None:
                contents[name] = path.read_bytes() if path.is_file() else None
            elif name in modified:
                if not path.is_file() or digest(path) != modified[name]:
                    raise ValueError('original modified runtime header unavailable/content drift: ' + name)
                contents[name] = path.read_bytes()
            else:
                git_name = posixpath.join(prefix, name) if prefix else name
                result = subprocess.run(['git', '-C', str(runtime), 'show', revision + ':' + git_name],
                                        stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, check=False)
                contents[name] = result.stdout if result.returncode == 0 else None
        return contents[name]

    pending = [('generated', name) for name in files]
    visited, headers = set(), {}
    while pending:
        kind, name = pending.pop()
        if (kind, name) in visited:
            continue
        visited.add((kind, name))
        data = files[name].read_bytes() if kind == 'generated' else read_runtime(name)
        sha256 = hashlib.sha256(data).hexdigest()
        binding = {'size': len(data), 'sha256': sha256}
        (headers if kind == 'runtime' else generated_binding)[name] = binding
        # Conservative across #if branches. Macro includes cannot be proven by
        # this quoted-include binding, so fail closed rather than guess.
        for directive in _include_directives(data, sha256):
            match = re.fullmatch(r'"([^"\n]+)"\s*', directive)
            if not match:
                if directive.lstrip().startswith('<'):
                    continue  # compiler/standard-library headers: identity via compiler, not an SDK tree hash
                raise ValueError('unbound macro include in ' + name + ': ' + directive)
            quoted = match.group(1)
            if '\\' in quoted or quoted.startswith('/') or ':' in quoted:
                raise ValueError('unsupported quoted include in ' + name + ': ' + quoted)
            candidates = [(kind, posixpath.join(posixpath.dirname(name), quoted)),
                          ('generated', quoted), ('runtime', 'runtime/include/' + quoted)]
            for location, candidate in candidates:
                candidate = posixpath.normpath(candidate)
                if location == 'generated':
                    exists = candidate in files
                else:
                    exists = candidate.startswith(('runtime/include/', 'engine/include/')) and read_runtime(candidate) is not None
                if exists:
                    pending.append((location, candidate))
                    break
            else:
                raise ValueError('missing quoted header ' + quoted + ' included by ' + name)
    return {'generated_files': dict(sorted(generated_binding.items())),
            'runtime_headers': dict(sorted(headers.items()))}


def game_compile_commands(build: Path, generated_windows: str, include_windows: str,
                          compiler_windows: str, target: str, profile_windows: str | None = None) -> dict:
    """Capture actual flags, normalizing bound source/profile staging paths."""
    units = {}
    prefix = generated_windows.replace('\\', '/').rstrip('/') + '/'
    for entry in json.loads((build / 'compile_commands.json').read_text()):
        source = entry['file'].replace('\\', '/')
        if not source.casefold().startswith(prefix.casefold()):
            continue
        name = source[len(prefix):]
        # CMake's Windows commands use forward-slash paths; accepting arbitrary
        # Windows shell escaping here would make flag comparison ambiguous.
        command = entry.get('arguments')
        if command is None:
            command = [part.replace('"', '') for part in re.findall(r'(?:[^\s"]+|"[^"]*")+', entry['command'])]
        command = [part.replace('\\', '/') for part in command]
        if command[0].casefold() != compiler_windows.replace('\\', '/').casefold():
            raise ValueError('generated compiler path drift in compile_commands.json')
        flags, index = [], 1
        while index < len(command):
            item = command[index]
            if item == '-o':
                index += 2
                continue
            if item == '-c' and index + 1 < len(command) and command[index + 1].casefold() == source.casefold():
                index += 2
                continue
            item = item.replace(generated_windows, '$GENERATED').replace(include_windows, '$RUNTIME_INCLUDE')
            if profile_windows:
                profile = profile_windows.replace('\\', '/')
                if item.casefold() == ('-fprofile-use=' + profile).casefold():
                    # A compatible explicit archive may come from another
                    # workspace. Keep the content-addressed profile filename;
                    # omit only the staging root, never the profile digest.
                    item = '-fprofile-use=$PGO_INPUT/' + posixpath.basename(profile)
            flags.append(item)
            index += 1
        if name in units:
            raise ValueError('duplicate generated compile command: ' + name)
        units[name] = flags
    return {'target': target, 'units': dict(sorted(units.items())), 'basis': 'cmake-compile-commands'}


def validate_game_cache(prior: Path, runtime: Path, elf: Path, generated: Path,
                        compiler: Path, compile_binding: dict, *, allow_cpp_delta: bool = False,
                        optimization: dict | None = None) -> dict:
    """Read-only cache admission. The build caller may compile current source on a miss."""
    try:
        receipt_path = prior / 'build-receipt.json'
        prior_receipt = json.loads(receipt_path.read_text())
        if not isinstance(prior_receipt, dict):
            raise ValueError('invalid prior build receipt: expected an object')
        receipt_hash = digest(receipt_path)
        if prior_receipt.get('status') != 'built' or prior_receipt.get('platform') != 'windows-x64':
            raise ValueError('prior build must have status=built and platform=windows-x64')
        standard = build_optimization_tools().Optimization().identity()
        if prior_receipt.get('optimization', {}).get('identity', standard) != (optimization or standard):
            raise ValueError('player optimization/profile binding drift')
        if prior_receipt.get('elf_sha256') != digest(elf):
            raise ValueError('ELF binding drift')
        seeds = {k: hex(v) for k, v in bootstrap_entries(elf).items()}
        if prior_receipt.get('bootstrap_entries') != seeds:
            raise ValueError('bootstrap binding drift')
        archive = prior / 'build-cache/libps2game.a'
        archive_binding = file_binding(archive)
        if archive_binding != prior_receipt.get('build_cache', {}).get('libps2game.a'):
            raise ValueError('libps2game.a archive bytes drift from build_cache receipt')
        if prior_receipt.get('compiler') != str(compiler):
            raise ValueError('compiler path drift')
        compiler_hash = digest(compiler)
        if 'compiler_sha256' not in prior_receipt:
            raise ValueError('retired path-only cache receipt; rebuild with the native PC profile')
        if prior_receipt['compiler_sha256'] != compiler_hash:
            raise ValueError('compiler digest drift')
        if prior_receipt.get('compiler_target') != compile_binding.get('target'):
            raise ValueError('compiler target binding drift')
        compiler_verification = 'path-and-sha256'
        source = prior_receipt.get('runtime_source', {})
        if prior_receipt.get('runtime_revision') != source.get('revision'):
            raise ValueError('original runtime revision binding drift')
        old_generated = Path(prior_receipt.get('generated', ''))
        if not old_generated.is_absolute():
            raise ValueError('missing absolute prior generated input path')
        original = game_inputs(old_generated, runtime, source)
        current = game_inputs(generated, runtime)
        rebuilt, reused = [], []
        if allow_cpp_delta:
            same_binding(original, prior_receipt.get('game_inputs', {}), 'recorded game input binding')
            old_files, new_files = original['generated_files'], current['generated_files']
            if set(old_files) != set(new_files):
                raise ValueError('generated source set drift')
            roots = {name for name in old_files if '/' not in name and name.endswith('.cpp')}
            same_binding({k: v for k, v in new_files.items() if k not in roots},
                         {k: v for k, v in old_files.items() if k not in roots}, 'shared generated headers/non-root sources')
            # Check the OLD closure against today's bytes even if new code no
            # longer includes a dependency. Added hook headers are bound by the
            # new closure, but cannot silently shadow/change an old dependency.
            same_binding(game_inputs(old_generated, runtime)['runtime_headers'], original['runtime_headers'],
                         'original compile-time runtime header closure')
            rebuilt = sorted(k for k in roots if new_files[k] != old_files[k])
            reused = sorted(roots - set(rebuilt))
        else:
            same_binding(current['generated_files'], original['generated_files'], 'generated source/header file set or bytes')
            same_binding(current['runtime_headers'], original['runtime_headers'], 'original compile-time runtime header closure')
        same_binding(original, prior_receipt.get('game_inputs', {}), 'recorded game input binding')
        valid_compile = compile_binding == prior_receipt.get('game_compile')
        if not valid_compile:
            raise ValueError('generated game compile flags/target drift')
        origin = prior_receipt.get('game_cache', {}).get('origin', {
            'receipt_sha256': receipt_hash,
            'compiler_binding': compiler_verification,
            'generated_binding': 'recorded-sha256',
            'compile_binding': 'recorded-cmake-compile-commands',
            'runtime_header_binding': 'original-git-base-plus-modified-file-hashes',
        })
        return {'archive': archive, 'archive_binding': archive_binding, 'inputs': current,
                'old_generated': old_generated, 'original_inputs': original,
                'rebuilt_units': rebuilt, 'reused_units': reused,
                'provenance': {'mode': 'patched' if allow_cpp_delta else 'reused',
                               'prior_build': str(prior), 'prior_receipt_sha256': receipt_hash,
                               'prior_archive_binding': archive_binding,
                               'compiler_verification': compiler_verification, 'origin': origin}}
    except (OSError, KeyError, TypeError, json.JSONDecodeError, UnicodeError) as error:
        raise ValueError('game cache missing/invalid input: ' + str(error)) from error


def try_game_cache(*args, **kwargs):
    """A cache is optional acceleration, not a prerequisite for a source build."""
    try:
        return validate_game_cache(*args, **kwargs)
    except ValueError as error:
        print(f'[game-cache] not reusable: {error}; rebuilding generated code', flush=True)
        return None


def game_object_targets(build: Path, generated_windows: str, units: dict) -> dict[str, str]:
    """Only CMake/Ninja's ordinary root-TU object targets; never rebuild flags."""
    prefix = generated_windows.replace('\\', '/').rstrip('/') + '/'
    objects = {}
    ninja = (build / 'build.ninja').read_text().replace('$:', ':')
    for entry in json.loads((build / 'compile_commands.json').read_text()):
        source = entry['file'].replace('\\', '/')
        if not source.casefold().startswith(prefix.casefold()):
            continue
        name = source[len(prefix):]
        command = entry.get('arguments')
        if command is None:
            command = [part.replace('"', '') for part in re.findall(r'(?:[^\s"]+|"[^"]*")+', entry['command'])]
        outputs = [command[i + 1].replace('\\', '/') for i, flag in enumerate(command[:-1]) if flag == '-o']
        if (not re.fullmatch(r'[A-Za-z0-9_][A-Za-z0-9_.-]*\.cpp', name) or len(outputs) != 1
                or not re.fullmatch(r'CMakeFiles/ps2game\.dir/(?:[A-Za-z0-9_.-]+/)*' + re.escape(name) + r'\.(?:obj|o)', outputs[0])
                or any(part in ['.', '..'] for part in Path(outputs[0]).parts)):
            raise ValueError('unsafe/unexpected generated object target: ' + name + ': ' + repr(command))
        output = outputs[0]
        if not re.search(r'^build ' + re.escape(output) + r': CXX_COMPILER__ps2game[^\n]*', ninja, re.M):
            raise ValueError('generated object missing from real Ninja plan: ' + output)
        if name in objects:
            raise ValueError('duplicate generated object target: ' + name)
        objects[name] = output
    if set(objects) != set(units) or len({Path(p).name.casefold() for p in objects.values()}) != len(objects):
        raise ValueError('generated object source set/member collision')
    return dict(sorted(objects.items()))


def archive_members(path: Path, expected: set[str]) -> dict:
    """Hash exact object payloads without extracting hostile archive paths.

    llvm-ar's mingw COFF archives have two '/' symbol tables and a GNU long
    name table (NUL-terminated on COFF, /newline on ELF). Thin/BSD/foreign
    formats are deliberately not an admitted patch source.
    """
    data = path.read_bytes()
    if data[:8] != b'!<arch>\n':
        raise ValueError('unsupported/thin game archive')
    at, strings, symbols, objects = 8, None, 0, {}
    while at < len(data):
        header = data[at:at + 60]
        if len(header) != 60 or header[58:] != b'`\n' or not header[48:58].strip().isdigit():
            raise ValueError('invalid game archive member header')
        size = int(header[48:58])
        payload = data[at + 60:at + 60 + size]
        if len(payload) != size or at + 60 + size + size % 2 > len(data):
            raise ValueError('truncated game archive member')
        at += 60 + size + size % 2
        name = header[:16].decode('ascii').rstrip()
        if name in ['/', '/SYM64/']:
            symbols += 1
            if symbols > 2:
                raise ValueError('unexpected game archive symbol tables')
            continue
        if name == '//':
            if strings is not None:
                raise ValueError('duplicate game archive name table')
            strings = payload
            continue
        if re.fullmatch(r'/[0-9]+', name):
            offset = int(name[1:])
            if strings is None or offset >= len(strings) or (offset and strings[offset - 1:offset] not in [b'\n', b'\0']):
                raise ValueError('invalid game archive long member name')
            tail = strings[offset:]
            ends = [end for ending in [b'\0', b'/\n'] if (end := tail.find(ending)) >= 0]
            if not ends:
                raise ValueError('unterminated game archive member name')
            name = tail[:min(ends)].decode('ascii')
        else:
            name = name.removesuffix('/')
        if not re.fullmatch(r'[A-Za-z0-9_][A-Za-z0-9_.-]*\.cpp\.(?:obj|o)', name):
            raise ValueError('unsafe/unexpected game archive member: ' + name)
        if name.casefold() in {key.casefold() for key in objects}:
            raise ValueError('duplicate game archive member: ' + name)
        objects[name] = {'size': size, 'sha256': hashlib.sha256(payload).hexdigest()}
    if set(objects) != expected:
        raise ValueError('game archive member source set/count drift')
    return dict(sorted(objects.items()))


def verify_game_import(build: Path, archive_windows: str) -> dict:
    """Require both the cache request AND ps2run's actual link dependency."""
    archive = archive_windows.replace('\\', '/')
    cache = (build / 'CMakeCache.txt').read_text().replace('\\', '/')
    match = re.search(r'^PS2_GAME_LIB:FILEPATH=(.*)$', cache, re.M)
    if not match or match[1].casefold() != archive.casefold():
        raise ValueError('CMake did not consume PS2_GAME_LIB: cache path drift')
    ninja = (build / 'build.ninja').read_text().replace('\\', '/').replace('$:', ':')
    edge = re.search(r'^build ps2run\.exe: CXX_EXECUTABLE_LINKER[^\n]*\n(?:(?:  [^\n]*|)\n)*', ninja, re.M)
    if not edge:
        raise ValueError('CMake did not consume PS2_GAME_LIB: missing ps2run Ninja link edge')
    # An unused variable or no generated compile commands is not consumption.
    # Require the archive as a graph dependency AND in the linker libraries.
    lines = edge[0].splitlines()
    libraries = next((line.partition(' = ')[2] for line in lines if line.startswith('  LINK_LIBRARIES = ')), '')
    if (archive.casefold() not in [v.strip('"').casefold() for v in lines[0].split()]
            or archive.casefold() not in [v.strip('"').casefold() for v in libraries.split()]):
        raise ValueError('CMake did not consume PS2_GAME_LIB in ps2run link inputs')
    return {'archive_windows': archive, 'target': 'ps2run.exe',
            'cmake_cache': file_binding(build / 'CMakeCache.txt'), 'ninja_plan': file_binding(build / 'build.ninja')}


def patch_game_archive(admitted: dict, objects: dict, delta: Path, staged: Path, ar: Path, windows_run) -> dict:
    """Clone, replace exactly changed members, then verify every payload."""
    expected = {Path(p).name for p in objects.values()}
    before = archive_members(admitted['archive'], expected)
    shutil.copy2(admitted['archive'], staged)
    if file_binding(staged) != admitted['archive_binding']:
        raise ValueError('game archive changed while staging validated copy')
    rebuilt = admitted['rebuilt_units']
    compiled = {unit: file_binding(delta / objects[unit]) for unit in rebuilt}
    if rebuilt:
        windows_run([winpath(ar), 'rcs', winpath(staged),
                     *[winpath(delta / objects[unit]) for unit in rebuilt]])
    after = archive_members(staged, expected)
    for unit, output in objects.items():
        member = Path(output).name
        wanted = compiled[unit] if unit in compiled else before[member]
        if after[member] != wanted:
            raise ValueError('patched archive object bytes mismatch: ' + member)
    return {'rebuilt_units': rebuilt, 'reused_units': admitted['reused_units'],
            'objects': {unit: {'target': output, 'member': Path(output).name,
                               'action': 'rebuilt' if unit in compiled else 'reused',
                               'prior': before[Path(output).name], 'result': after[Path(output).name]}
                        for unit, output in objects.items()},
            'archiver': {'path': str(ar), **file_binding(ar)}, 'archive_binding': file_binding(staged)}


# Stable composition order for the supported native PC executable. The last
# stage owns generated/, so no partially instrumented executable is produced.
FMV_PRODUCER_HEADERS = ('runtime/include/at1_fmv_hooks.hpp', 'runtime/include/at1_fmv_frame.hpp',
                        'runtime/include/at1_fmv_subtitles.hpp')
NATIVE_API_TRANSFORMS = frozenset(('fastboot', 'pointer', 'dialogue_pointer', 'recipe_pointer',
                                   'menu_keyboard', 'battle_pointer', 'save_backgrounds'))
NATIVE_TRANSFORMS = (
    ('text', 'at1-text-instrumentation.json'),
    ('fastboot', 'fastboot-hooks-receipt.json'),
    ('widescreen', 'at1-widescreen-instrumentation.json'),
    ('fmv', 'at1-fmv-instrumentation.json'),
    ('dialogue_pointer', 'dialogue-pointer-hooks-receipt.json'),
    ('pointer', 'pointer-hooks-receipt.json'),
    ('recipe_pointer', 'recipe-pointer-hooks-receipt.json'),
    ('menu_keyboard', 'at1-menu-keyboard-instrumentation.json'),
    ('battle_pointer', 'at1-battle-pointer-instrumentation.json'),
    ('ui_text', 'at1-ui-instrumentation.json'),
    ('name_text', 'at1-name-instrumentation.json'),
    # Save art only edits the menu-keyboard-owned IPU decode unit. Bind its
    # output before the resource/audio/effect/label receipt chain begins so
    # those consecutive content transitions still check exact inventories.
    ('save_backgrounds', 'at1-save-backgrounds-instrumentation.json'),
    ('resource', 'at1-resource-instrumentation.json'),
    ('audio', 'at1-audio-instrumentation.json'),
    ('authored_effect', 'at1-authored-effect-instrumentation.json'),
    ('texture_label', 'at1-texture-label-instrumentation.json'),
)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--runtime', type=Path, required=True)
    parser.add_argument('--translator', type=Path, required=True)
    parser.add_argument('--elf', type=Path, required=True)
    parser.add_argument('--generated', type=Path, required=True)
    parser.add_argument('--destination', type=Path, required=True)
    parser.add_argument('--sdk-root', type=Path, default=Path('/home/xipong/agent-work-main/toolchains'))
    parser.add_argument('--jobs', type=int, help='compiler workers (default: available CPU/memory budget)')
    optimization_tools = build_optimization_tools()
    optimization_tools.add_arguments(parser)
    parser.add_argument('--cache-dir', type=Path,
                        help='persistent build cache (default: SDK_ROOT/at1-build-cache)')
    parser.add_argument('--no-build-cache', action='store_true',
                        help='disable the persistent Ninja workspace; build in fresh agent-storage')
    parser.add_argument('--qualify-authored-effects', action='store_true',
                        help='build the private source-bound native effect candidate (not exportable as PLAYER)')
    parser.add_argument('--qualify-native-models', action='store_true',
                        help='include HiP pre-VIF producer-only Shadow qualification')
    parser.add_argument('--qualify-scene-geometry', action='store_true',
                        help='include the private pre-GIF scene geometry path and ordered runtime diagnostics')
    parser.add_argument('--source-binding', type=Path, help='exact reviewed private-runtime patch manifest')
    caches = parser.add_mutually_exclusive_group()
    caches.add_argument('--game-cache', type=Path, metavar='PRIOR_BUILD_DIR',
                        help='require and reuse compatible libps2game.a; refuse invalid or changed cache inputs')
    caches.add_argument('--game-cache-patch', type=Path, metavar='PRIOR_BUILD_DIR',
                        help='require compatible archive and compile changed units; refuse invalid or missing patch inputs')
    args = parser.parse_args()
    if args.qualify_native_models and not args.qualify_authored_effects:
        parser.error('--qualify-native-models requires --qualify-authored-effects')
    if args.qualify_scene_geometry and not args.qualify_authored_effects:
        parser.error('--qualify-scene-geometry requires --qualify-authored-effects')
    try:
        workspace_tools = build_workspace_tools()
        args.jobs = workspace_tools.default_jobs(args.jobs)
        optimization = optimization_tools.Optimization.from_arguments(args)
    except (ValueError, OSError) as error:
        parser.error(str(error))
    if not os.environ.get('AGENT_OBJ_DIR'):
        parser.error('run through agent-storage')
    runtime = args.runtime.resolve(strict=True)
    elf = args.elf.resolve(strict=True)
    generated = args.generated.resolve()
    destination = args.destination.resolve()
    if destination.exists() or (generated.exists() and any(generated.iterdir())):
        parser.error('refusing to overwrite a prior revision')
    try:
        source = source_identity(runtime, args.source_binding)
        canonical_sources = validate_native_sources(runtime, ui_text_hooks=True,
                                                     name_text_hooks=True,
                                                     battle_pointer_hooks=True,
                                                     texture_label_hooks=True)
    except (ValueError, OSError) as error:
        parser.error(str(error))
    sdk = args.sdk_root.resolve(strict=True)
    compiler_dir = sdk / 'llvm-mingw/llvm-mingw-20260616-ucrt-x86_64/bin'
    compiler = compiler_dir / 'clang++.exe'
    ar = compiler_dir / 'llvm-ar.exe'
    ranlib = compiler_dir / 'llvm-ranlib.exe'
    cmake = sdk / 'cmake-windows/cmake-3.31.8-windows-x86_64/bin/cmake.exe'
    ninja = sdk / 'ninja-windows/ninja.exe'
    deps = sdk / 'ps2-native-deps/windows-x64'
    for path in [compiler, cmake, ninja, deps / 'wgpu-native/lib/libwgpu_native.a', deps / 'sdl2/bin/SDL2.dll']:
        if not path.is_file():
            parser.error('missing shared dependency: ' + str(path))
    if args.game_cache_patch is not None and not ar.is_file():
        parser.error('missing shared archiver: ' + str(ar))
    if optimization.lto == 'thin':
        for path in (ar, ranlib):
            if not path.is_file():
                parser.error('ThinLTO requires the matching LLVM archive tool: ' + str(path))
    out = Path(os.environ['AGENT_OUT_DIR'])
    build = Path(os.environ['AGENT_OBJ_DIR']) / 'w'
    build.mkdir(parents=True)
    raw = Path(os.environ['AGENT_OBJ_DIR']) / 'raw-generated'
    raw.mkdir(parents=True, exist_ok=True)
    seeds = bootstrap_entries(elf)
    entries = raw / 'bootstrap-entries.txt'
    entries.write_text(''.join(f'{value:x}\n' for value in seeds.values()))
    log = out / 'build.log'
    source_hash = digest(elf)
    receipt = {'platform': 'windows-x64', 'runtime_revision': source['revision'], 'runtime_source': source,
               'canonical_native_sources': canonical_sources,
               'elf_sha256': source_hash, 'elf': str(elf), 'bootstrap_entries': {k: hex(v) for k, v in seeds.items()},
               'generated': str(generated), 'compiler': str(compiler), 'compiler_sha256': digest(compiler),
               'optimization': optimization.receipt(),
               'commands': [], 'status': 'started'}
    project = Path(__file__).resolve().parents[1]
    entrypoint_files = (
        'native/port_launcher.cpp', 'native/at1_battle_text.hpp',
        'native/at1_player_settings.hpp', 'native/at1_resource_selection.hpp', 'native/at1_utf8.hpp', 'native/at1_named_text.hpp',
    )
    receipt['entrypoint'] = {'format': 'at1-embedded-windows-v1', 'public': 'ArTonelico.exe'}
    receipt['entrypoint_source_files'] = {name: digest(project / name) for name in entrypoint_files}
    if 'native/at1_font_profiles.hpp' in canonical_sources:
        font_tools = font_profile_tools()
        entrypoint_files += (font_tools.READER, font_tools.TOOL)
        receipt['entrypoint_source_files'].update({name: digest(project / name) for name in entrypoint_files[-2:]})
        receipt['font_assets'] = font_tools.admit(project)
    receipt['entrypoint_game_data'] = {'magic': 'AT1LAY01', 'requires': ['boot.elf', 'disc.at1layout']}
    if 'host/at1_cursor.hpp' in source.get('source_files', source.get('modified_files', {})):
        receipt['cursor_assets'] = {name: file_binding(Path(__file__).resolve().parents[1] / name)
                                    for name in CURSOR_FILES}
    if HD_SAMPLING_SOURCE in canonical_sources:
        receipt['native_hd'] = {
            'environment': 'PS2_NATIVE_TEXTURES', 'backend': 'native-wgpu',
            'source_files': {name: canonical_sources[name]
                             for name in (*HD_NATIVE_SOURCES, HD_SAMPLING_SOURCE)}}
    translator = args.translator.resolve(strict=True)
    receipt['translator'] = {'path': str(translator), **file_binding(translator)}
    driver = Path(__file__).resolve()
    receipt['build_driver'] = {'path': str(driver), **file_binding(driver)}
    # One production profile: the ordered native producer chain is part of
    # every executable. Source instrumentation is separate from user choices
    # such as language, opening skip and display aspect ratio.
    transform_order = list(NATIVE_TRANSFORMS)
    if args.qualify_native_models:
        from instrument_native_model_author_units import RESULT
        transform_order.insert(-1, ('native_model_author', RESULT))
        receipt['qualify_native_models'] = True
    if args.qualify_scene_geometry:
        from instrument_scene_geometry_units import RESULT
        transform_order.insert(-1, ('scene_geometry', RESULT))
        receipt['qualify_scene_geometry'] = True
    transforms = [(mode, hook_script(mode), result_name) for mode, result_name in transform_order]
    receipt['build_profile'] = ('at1-private-authored-effects-v1' if args.qualify_authored_effects else 'at1-native-pc-v1')
    for mode, script, _ in transforms:
        receipt[mode + '_hooks'] = {'script': {'path': str(script), **file_binding(script)},
                                   'interpreter': {'path': sys.executable, **file_binding(Path(sys.executable))}}
        if mode == 'texture_label':
            receipt[mode + '_hooks']['source_files'] = texture_label_source_files(driver.parents[1])
        if mode == 'authored_effect':
            receipt[mode + '_hooks']['asset_instrumenter'] = file_binding(hook_script('effect_asset'))
    if any(n in canonical_sources for n in SLICE_NATIVE_SOURCES):
        receipt['resource_manifest'] = resource_manifest_binding()
    if args.game_cache_patch is not None:
        receipt['archiver'] = {'path': str(ar), **file_binding(ar)}
    started = time.monotonic()
    receipt['jobs'] = args.jobs
    receipt['timings'] = {}
    workspace_stack = ExitStack()
    destination_created = False
    # CMD pushd drive mappings are shared by concurrent Windows processes.
    # Keep one owner across preflight, compilation and archive/link commands;
    # a second build using the same SDK must not recycle its temporary drive.
    native_lock = (sdk / '.at1-windows-build.lock').open('a+b')

    def run(command: list[str]) -> None:
        receipt['commands'].append(command)
        print('+', ' '.join(command), flush=True)
        with log.open('ab') as stream:
            stream.write(('\n+ ' + ' '.join(command) + '\n').encode())
            environment = os.environ.copy()
            environment['TEMP'] = winpath(Path(os.environ['AGENT_RUN_DIR']))
            environment['TMP'] = environment['TEMP']
            inherited = [item for item in environment.get('WSLENV', '').split(':') if item and item.split('/')[0] not in {'TEMP', 'TMP'}]
            environment['WSLENV'] = ':'.join(inherited + ['TEMP', 'TMP'])
            result = subprocess.run(command, stdout=stream, stderr=subprocess.STDOUT, check=False, env=environment)
        if result.returncode:
            print('\n'.join(log.read_text(errors='replace').splitlines()[-60:]), flush=True)
            raise subprocess.CalledProcessError(result.returncode, command)

    def windows_run(*commands: list[str], workdir: Path | None = None) -> None:
        command = mapped_windows_command(workdir if workdir is not None else build, list(commands))
        # Process-local recovery for WSL's binfmt launch handoff. Keep the
        # same mapped CMD sequence and do not touch the host's registrations.
        if os.environ.get('AT1_WSL_BUILD_EXPLICIT_INIT') == '1':
            command.insert(0, '/init')
        run(command)

    try:
        import fcntl  # WSL execution only; keep bootstrap/source imports portable.
        lock_started = time.monotonic()
        fcntl.flock(native_lock, fcntl.LOCK_EX)
        receipt['timings']['sdk_lock_wait_seconds'] = round(time.monotonic() - lock_started, 3)
        if destination.exists() or (generated.exists() and any(generated.iterdir())):
            raise FileExistsError('refusing to overwrite a prior revision after acquiring the SDK lock')
        target = subprocess.check_output([str(compiler), '-dumpmachine'], text=True).strip()
        receipt['compiler_target'] = target
        if target != WINDOWS_TARGET:
            raise ValueError('unexpected compiler target: ' + target)
        generation_started = time.monotonic()
        run([str(translator), str(elf), '--entries', str(entries), *retail_aot_args(source_hash), '--out', str(raw)])
        stage = raw
        for index, (mode, script, result_name) in enumerate(transforms):
            # The text instrumenter's flat inventory reads EVERY file. Never
            # transform in place or mutate a stage after the next snapshot.
            result = generated if index == len(transforms) - 1 else Path(os.environ['AGENT_OBJ_DIR']) / (mode + '-generated')
            raw_inputs = game_inputs(stage, runtime)
            if mode in NATIVE_API_TRANSFORMS:
                # This helper owns its exact source/ELF binding and fresh-output
                # checks. Preserve its returned receipt without guessing a CLI.
                options = {'desktop_modal': True} if mode in ('pointer', 'recipe_pointer') else {}
                transformed = apply_api_transform(script, stage, result, elf, **options)
                if mode in ('pointer', 'recipe_pointer', 'menu_keyboard'):
                    receipt[mode + '_hooks']['staged_adapter_sources'] = validate_pointer_sources(runtime, transformed, mode=mode)
                if mode == 'recipe_pointer':
                    receipt['recipe_pointer_hooks']['setter_sources'] = {
                        name: file_binding(runtime / name) for name in
                        ('runtime/src/kernel.cpp', 'runtime/include/ps2/recipe_pointer_setter.hpp', 'runtime/include/ps2/items_target_setter.hpp')}
                if mode == 'battle_pointer':
                    expected = {Path(name).name: canonical_sources[name] for name in BATTLE_NATIVE_SOURCES}
                    same_binding(transformed.get('module', {}), expected, 'battle module source binding')
                    receipt['battle_pointer_hooks']['staged_module_sources'] = {
                        staged: canonical_sources[public] for public, staged in BATTLE_NATIVE_SOURCES.items()}
                    receipt['battle_pointer_hooks']['setter_sources'] = {
                        name: file_binding(runtime / name) for name in
                        ('runtime/src/kernel.cpp', 'runtime/include/ps2/battle_pointer_setter.hpp')}
                if mode == 'save_backgrounds':
                    save_header = 'native/at1_save_phase_art.hpp'
                    same_binding(transformed.get('module_sources', {}), {save_header: canonical_sources[save_header]},
                                 'Save Backgrounds module source binding')
                    receipt['save_backgrounds_hooks']['staged_module_sources'] = {
                        native_mirrors('at1_save_phase_art.hpp')[save_header]: canonical_sources[save_header]}
                if mode in ('battle_pointer', 'menu_keyboard', 'save_backgrounds'):
                    if json.loads((result / result_name).read_text()) != transformed:
                        raise ValueError(mode + ' instrumenter receipt/return mismatch')
                else:
                    with (result / result_name).open('x', encoding='utf-8') as stream:
                        json.dump(transformed, stream, indent=2)
                        stream.write('\n')
                receipt[mode + '_hooks']['execution'] = ('instrument(source, destination, elf, desktop_modal=True)'
                                                         if options else 'instrument(source, destination, elf)')
            else:
                binding = out / (mode + '-hooks-binding.json')
                flags = ['--qualification'] if mode == 'authored_effect' and args.qualify_authored_effects else []
                run([sys.executable, str(script), 'snapshot', '--input', str(stage), '--elf', str(elf),
                     '--binding', str(binding), *flags])
                run([sys.executable, str(script), 'apply', '--input', str(stage), '--elf', str(elf),
                     '--binding', str(binding), '--output', str(result), *flags])
                receipt[mode + '_hooks']['binding'] = {'path': str(generated / binding.name), **file_binding(binding)}
                if mode in ('ui_text', 'name_text', 'texture_label'):
                    transformed = json.loads((result / result_name).read_text())
                    owners = (('at1_ui_text', 'at1_input_prompts', 'at1_system_menu') if mode == 'ui_text'
                              else ('at1_texture_labels',) if mode == 'texture_label' else ('at1_name_text',))
                    sources = ({**RU_NATIVE_SOURCES, **SYSTEM_NATIVE_SOURCES} if mode == 'ui_text' else
                               {**TEXTURE_LABEL_NATIVE_SOURCES, **SYSTEM_NATIVE_SOURCES} if mode == 'texture_label' else NAME_NATIVE_SOURCES)
                    expected = {'native/'+owner+ext: canonical_sources['native/'+owner+ext]
                                for owner in owners for ext in ('.hpp', '.cpp')}
                    if mode in ('ui_text', 'texture_label'):
                        expected['native/at1_native_ui.hpp'] = canonical_sources['native/at1_native_ui.hpp']
                    if mode == 'texture_label':
                        expected.update({name: canonical_sources[name] for name in TEXTURE_LABEL_NATIVE_SOURCES})
                    if mode == 'ui_text':
                        for header in ('native/at1_text_layout.hpp', 'native/at1_help_layout.hpp'):
                            expected[header] = canonical_sources[header]
                        expected.update({name: canonical_sources[name] for name in SYSTEM_NATIVE_SOURCES if name!='native/at1_native_ui_bridge.hpp'})
                    same_binding(transformed.get('module_sources', {}), expected,
                                 ('UI' if mode == 'ui_text' else 'Name')+' module source binding')
                    receipt[mode+'_hooks']['staged_module_sources'] = {
                        sources[name]: value for name, value in expected.items()}
                    if mode == 'ui_text':
                        expected_profile = ui_source_profile()
                        same_binding(transformed.get('source_profile', {}), expected_profile,
                                     'UI source profile')
                        receipt[mode+'_hooks']['source_profile'] = expected_profile
            receipt[mode + '_hooks'].update({'raw_generated': str(stage), 'raw_inputs': raw_inputs,
                'receipt': {'path': str(generated / result_name), **file_binding(result / result_name)}})
            stage = result
        # Bindings are sidecars, published only AFTER all fresh-output transforms.
        for mode, _, _ in transforms:
            if 'binding' in receipt[mode + '_hooks']:
                shutil.copy2(out / (mode + '-hooks-binding.json'), generated / (mode + '-hooks-binding.json'))
        receipt['game_inputs'] = game_inputs(generated, runtime)
        validate_texture_label_receipt(generated, runtime, receipt)
        ui_binding = validate_ui_profile_receipt(generated, receipt)
        if ui_binding:
            receipt['ui_source_profile'] = ui_binding
        slices = validate_slice_receipts(generated, runtime, receipt)
        if slices:
            receipt['native_slices'] = slices
        receipt['timings']['generation_seconds'] = round(time.monotonic() - generation_started, 3)
        compile_runtime, compile_generated, compile_project = runtime, generated, project
        # Explicit archive import/patch is a separate, checked request. The
        # normal build needs no previous generated path or manually kept receipt.
        persistent = not args.no_build_cache and args.game_cache is None and args.game_cache_patch is None
        if persistent:
            workspace = workspace_stack.enter_context(workspace_tools.Workspace(
                (args.cache_dir or sdk / 'at1-build-cache').resolve(), {
                    'driver': 'windows-llvm-mingw-v1',
                    'sdk': str(sdk), 'compiler': str(compiler),
                    'compiler_sha256': receipt['compiler_sha256'], 'target': target,
                    'cmake': file_binding(cmake), 'ninja': file_binding(ninja),
                    'compile_policy': 'Release;C++20;-ffp-contract=off;at1-native-pc-v1',
                    **optimization.cache_identity(),
                }))
            compile_project = workspace.source
            compile_runtime = workspace.source / 'upstream/runtime'
            compile_generated = workspace.generated
            sync_started = time.monotonic()
            synced = {
                'runtime': workspace_tools.sync_tree(runtime, compile_runtime, names=source['source_files']),
                'native': workspace_tools.sync_tree(project / 'native', compile_project / 'native'),
                'generated': workspace_tools.sync_tree(generated, compile_generated),
            }
            build = workspace.build
            receipt['build_workspace'] = {'mode': 'incremental', 'path': str(workspace.root),
                                          'reused': workspace.reused, 'synced': synced}
            receipt['timings']['workspace_lock_wait_seconds'] = round(workspace.wait_seconds, 3)
            receipt['timings']['workspace_sync_seconds'] = round(time.monotonic() - sync_started, 3)
            print(f'[build-cache] {workspace.root} ({"warm" if workspace.reused else "cold"}), jobs={args.jobs}', flush=True)
        else:
            receipt['build_workspace'] = {'mode': 'disabled' if args.no_build_cache else 'explicit-game-archive'}
        profile_snapshot = optimization.stage_profile(build.parent / 'pgo-inputs')
        profile_windows = winpath(profile_snapshot) if profile_snapshot else None
        if optimization.generate is not None:
            optimization.generate.mkdir(parents=True, exist_ok=True)
        planning_started = time.monotonic()
        # Keep Ninja-generated object/depfile paths short on the UNC-backed
        # native Windows build route, including temporary output names.
        configure = [winpath(cmake), '-S', winpath(compile_runtime), '-B', '.', '-G', 'Ninja',
                     '-DCMAKE_BUILD_TYPE=Release', '-DCMAKE_OBJECT_PATH_MAX=160',
                     '-DCMAKE_EXPORT_COMPILE_COMMANDS=ON', '-DPS2_GAME_LIB=', '-DPS2_RUNTIME_LIB=',
                     '-DCMAKE_CXX_COMPILER=' + winpath(compiler), '-DCMAKE_MAKE_PROGRAM=' + winpath(ninja),
                     '-DCMAKE_CXX_FLAGS=-ffp-contract=off', '-DPS2_GENERATED=' + winpath(compile_generated),
                     '-DPS2_WGPU_DIR=' + winpath(deps / 'wgpu-native'),
                     '-DSDL2_DIR=' + winpath(deps / 'sdl2/lib/cmake/SDL2')]
        configure.append('-DPS2_EMBEDDED_PLAYER_SOURCE=' + winpath(compile_project / entrypoint_files[0]))
        configure.extend(optimization.cmake_options(profile_snapshot, winpath))
        if optimization.lto == 'thin':
            configure.extend(('-DCMAKE_AR=' + winpath(ar), '-DCMAKE_RANLIB=' + winpath(ranlib)))
        compile_command = [winpath(cmake), '--build', '.', '--parallel', str(args.jobs), '--target', 'ps2run']
        receipt['mapped_configure'] = configure
        plan = Path(os.environ['AGENT_OBJ_DIR']) / ('delta' if args.game_cache_patch is not None else 'plan')
        plan.mkdir()
        compile_inputs = (winpath(compile_generated), winpath(compile_runtime / 'runtime/include'),
                          winpath(compiler), target, profile_windows)
        expected_units = {name for name in receipt['game_inputs']['generated_files']
                          if '/' not in name and name.endswith('.cpp')}
        plan_files = ('compile_commands.json', 'build.ninja')

        def bind_compile_plan():
            binding = game_compile_commands(plan, *compile_inputs)
            if set(binding['units']) != expected_units:
                raise ValueError('CMake generated compile source set drift')
            receipt['game_compile'] = binding
            receipt['game_compile_plan'] = {name: file_binding(plan / name) for name in plan_files}
            return binding

        game_archive = build / 'libps2game.a'
        receipt['game_cache'] = {'mode': 'incremental' if persistent else 'compiled'}
        prior = args.game_cache if args.game_cache is not None else args.game_cache_patch
        if prior is not None:
            # Only archive admission needs a separately configured full target:
            # use its real CMake flags before importing any object bytes.
            windows_run(configure, workdir=plan)
            compile_binding = bind_compile_plan()
            # An explicit reuse/patch request is a checked build contract. A
            # fresh source build remains available by omitting both options.
            admitted = validate_game_cache(prior.resolve(), runtime, elf, generated, compiler, compile_binding,
                                           allow_cpp_delta=args.game_cache_patch is not None,
                                           optimization=optimization.identity())
        if prior is not None:
            game_archive = build / 'validated-libps2game.a'
            receipt['game_cache'] = admitted['provenance']
            if args.game_cache_patch is not None:
                objects = game_object_targets(plan, winpath(generated), compile_binding['units'])
                # Reject a malformed/foreign archive before even delta compilation.
                archive_members(admitted['archive'], {Path(p).name for p in objects.values()})
                delta = plan
                changed_targets = [objects[unit] for unit in admitted['rebuilt_units']]
                if changed_targets:
                    # Keep the exact planned binary directory AND its identity.
                    # Reset only CMake's released-drive cache, through Windows,
                    # then reconfigure/build in that same CMD lifetime.
                    windows_run([winpath(cmake), '-E', 'rm', '-f', 'CMakeCache.txt'],
                                configure, [winpath(cmake), '--build', '.', '--parallel', str(args.jobs),
                                            '--target', *changed_targets], workdir=delta)
                    if (game_compile_commands(delta, winpath(generated), winpath(runtime / 'runtime/include'),
                                              winpath(compiler), target, profile_windows) != compile_binding
                            or game_object_targets(delta, winpath(generated), compile_binding['units']) != objects):
                        raise RuntimeError('delta generated compile contract changed during native compilation')
                    actual_objects = {p.relative_to(delta).as_posix() for p in (delta / 'CMakeFiles/ps2game.dir').rglob('*')
                                      if p.is_file() and p.suffix in ['.obj', '.o']}
                    if actual_objects != set(changed_targets):
                        raise RuntimeError('delta build did not compile exactly the changed generated objects')
                receipt['game_cache'].update(patch_game_archive(admitted, objects, delta, game_archive, ar, windows_run))
            else:
                shutil.copy2(admitted['archive'], game_archive)
                if file_binding(game_archive) != admitted['archive_binding']:
                    raise ValueError('game archive changed while staging validated copy')
            staged_binding = file_binding(game_archive)
            imported = [item for item in configure if not item.startswith('-DPS2_GAME_LIB=')]
            imported.append('-DPS2_GAME_LIB=' + winpath(game_archive))
            receipt['mapped_configure'] = imported
            imported_plan = Path(os.environ['AGENT_OBJ_DIR']) / 'import-plan'
            imported_plan.mkdir()
            windows_run(imported, workdir=imported_plan)
            if game_compile_commands(imported_plan, winpath(generated), winpath(runtime / 'runtime/include'),
                                     winpath(compiler), target, profile_windows)['units']:
                raise ValueError('CMake did not consume PS2_GAME_LIB; generated game would be recompiled')
            verify_game_import(imported_plan, winpath(game_archive))
            configure = imported
        receipt['timings']['planning_seconds'] = round(time.monotonic() - planning_started, 3)
        compile_started = time.monotonic()
        build_commands = []
        if persistent:
            # pushd may assign a different drive on the next invocation. Renew
            # CMake's absolute binary-directory mapping in this CMD lifetime,
            # keeping the Ninja log, dependency database and compiled objects.
            build_commands.append([winpath(cmake), '-E', 'rm', '-f', 'CMakeCache.txt'])
        build_commands.append(configure)
        if prior is None:
            # One configure in the actual build tree. Snapshot its inputs to
            # validation before Ninja can regenerate them, without releasing
            # this CMD lifetime's drive mapping.
            build_commands.append([winpath(cmake), '-E', 'copy', *plan_files, winpath(plan)])
        windows_run(*build_commands, compile_command)
        receipt['timings']['configure_build_seconds'] = round(time.monotonic() - compile_started, 3)
        validation_started = time.monotonic()
        if prior is None:
            compile_binding = bind_compile_plan()
        final_compile = game_compile_commands(build, *compile_inputs)
        if ((prior is None and final_compile != compile_binding)
                or (prior is not None and final_compile['units'])):
            raise RuntimeError('generated game compile contract changed during native compilation')
        if prior is not None:
            receipt['game_cache']['consumer'] = verify_game_import(build, winpath(game_archive))
        if digest(elf) != source_hash:
            raise RuntimeError('ELF changed during native compilation')
        if digest(compiler) != receipt['compiler_sha256']:
            raise RuntimeError('compiler changed during native compilation')
        optimization.verify(profile_snapshot)
        if file_binding(translator) != {k: v for k, v in receipt['translator'].items() if k != 'path'}:
            raise RuntimeError('translator changed during native compilation')
        validate_transform_inputs(receipt, runtime)
        validate_texture_label_receipt(generated, runtime, receipt)
        if validate_ui_profile_receipt(generated, receipt) != receipt.get('ui_source_profile', {}):
            raise RuntimeError('UI source profile changed during native compilation')
        if game_inputs(generated, runtime) != receipt['game_inputs']:
            raise RuntimeError('generated game/header inputs changed during native compilation')
        if persistent and game_inputs(compile_generated, compile_runtime) != receipt['game_inputs']:
            raise RuntimeError('staged game/header inputs changed during native compilation')
        if validate_slice_receipts(generated, runtime, receipt) != receipt.get('native_slices', {}):
            raise RuntimeError('native slice receipts changed during native compilation')
        if source_identity(runtime, args.source_binding) != source:
            raise RuntimeError('runtime source changed during native compilation')
        for name, expected in receipt.get('cursor_assets', {}).items():
            if file_binding(Path(__file__).resolve().parents[1] / name) != expected:
                raise RuntimeError('cursor source changed during native compilation: ' + name)
        if validate_native_sources(runtime, ui_text_hooks=True,
                                    name_text_hooks=True,
                                    battle_pointer_hooks=True,
                                    texture_label_hooks=True) != canonical_sources:
            raise RuntimeError('canonical native sources changed during native compilation')
        if prior is not None:
            if (file_binding(game_archive) != staged_binding
                    or file_binding(admitted['archive']) != admitted['archive_binding']
                    or digest(prior.resolve() / 'build-receipt.json') != admitted['provenance']['prior_receipt_sha256']):
                raise RuntimeError('validated game archive/origin changed during native compilation')
        if args.game_cache_patch is not None:
            if file_binding(ar) != {k: v for k, v in receipt['archiver'].items() if k != 'path'}:
                raise RuntimeError('archiver changed during native compilation')
            if game_inputs(admitted['old_generated'], runtime)['generated_files'] != admitted['original_inputs']['generated_files']:
                raise RuntimeError('original generated source changed during native compilation')
            for unit in admitted['rebuilt_units']:
                if file_binding(delta / objects[unit]) != receipt['game_cache']['objects'][unit]['result']:
                    raise RuntimeError('compiled delta object changed during native compilation')
        if receipt['entrypoint_source_files'] != {name: digest(project / name) for name in entrypoint_files}:
            raise RuntimeError('embedded player sources changed during native compilation')
        compile_plan = json.loads((build / 'compile_commands.json').read_text())
        units = [row for row in compile_plan if Path(row['file'].replace('\\', '/')).name == 'port_launcher.cpp']
        if len(units) != 1 or '-DAT1_EMBEDDED_PLAYER' not in units[0]['command']:
            raise RuntimeError('embedded entrypoint is absent from the engine compile')
        link_plan = (build / 'build.ninja').read_text()
        links = [line for line in link_plan.splitlines() if line.startswith('build ps2run.exe:')]
        if len(links) != 1 or 'port_launcher.cpp.obj' not in links[0]:
            raise RuntimeError('embedded entrypoint is absent from the engine link')
        destination.mkdir(parents=True)
        destination_created = True
        shutil.copy2(build / 'ps2run.exe', destination / 'ArTonelico.exe')
        (destination / 'ArTonelico.exe').chmod(0o755)
        shutil.copy2(deps / 'sdl2/bin/SDL2.dll', destination / 'SDL2.dll')
        for name in ['libc++.dll', 'libunwind.dll', 'libwinpthread-1.dll']:
            if (compiler_dir / name).is_file():
                shutil.copy2(compiler_dir / name, destination / name)
        for name in receipt.get('cursor_assets', {}):
            (destination / name).parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(Path(__file__).resolve().parents[1] / name, destination / name)
        if 'font_assets' in receipt:
            font_profile_tools().install(project, destination, receipt['font_assets'])
        cache = destination / 'build-cache'
        cache.mkdir()
        shutil.copy2(game_archive, cache / 'libps2game.a')
        shutil.copy2(build / 'libps2runtime.a', cache / 'libps2runtime.a')
        receipt['build_cache'] = {p.name: file_binding(p) for p in cache.iterdir()}
        if prior is not None and receipt['build_cache']['libps2game.a'] != staged_binding:
            raise RuntimeError('validated game archive changed during publication')
        receipt['status'] = 'built'
        payload_names = ([p.name for p in destination.iterdir() if p.is_file()]
                         + list(receipt.get('cursor_assets', {})) + list(receipt.get('font_assets', {})))
        receipt['payload'] = {name: file_binding(destination / name) for name in payload_names}
        receipt['timings']['validation_publish_seconds'] = round(time.monotonic() - validation_started, 3)
        print('Native Windows runtime:', destination, flush=True)
    except Exception as error:
        receipt['status'] = 'failed'
        receipt['error'] = str(error)
        raise
    finally:
        workspace_stack.close()
        native_lock.close()
        receipt['elapsed_seconds'] = round(time.monotonic() - started, 3)
        (out / 'build-receipt.json').write_text(json.dumps(receipt, indent=2) + '\n')
        # Another invocation can claim the destination after our preflight.
        if destination_created:
            shutil.copy2(out / 'build-receipt.json', destination / 'build-receipt.json')
    return 0


if __name__ == '__main__':
    raise SystemExit(main())











