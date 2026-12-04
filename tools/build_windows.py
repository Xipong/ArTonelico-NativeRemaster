#!/usr/bin/env python3
"""Build the game-specific native Windows/SDL2/vulkan executable with shared SDKs.

The Linux translator emits C++, but every shipped object is compiled by Windows
llvm-mingw. A persistent Ninja workspace reuses game and runtime objects between
isolated runs; each invocation still publishes its own source-bound output.
"""
from __future__ import annotations
import argparse
import ast
from contextlib import ExitStack

import errno
import hashlib
import importlib.util
import json
import os
from pathlib import Path
import posixpath
import re
import secrets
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


def native_source_tools():
    """Use the same source inventory for direct and absolute-path imports."""
    script = Path(__file__).with_name('native_sources.py')
    if not script.is_file() or script.is_symlink():
        raise ValueError('native source mapping helper missing/symlink')
    spec = importlib.util.spec_from_file_location('_at1_native_sources', script)
    helper = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(helper)
    return helper


_NATIVE_SOURCES = native_source_tools()
input_source_profiles = _NATIVE_SOURCES.input_source_profiles
native_mirrors = _NATIVE_SOURCES.native_mirrors
POINTER_NATIVE_SOURCES = _NATIVE_SOURCES.POINTER_NATIVE_SOURCES
DESKTOP_NATIVE_SOURCES = _NATIVE_SOURCES.DESKTOP_NATIVE_SOURCES
RECIPE_DESKTOP_NATIVE_SOURCES = _NATIVE_SOURCES.RECIPE_DESKTOP_NATIVE_SOURCES
TEXT_NATIVE_SOURCES = _NATIVE_SOURCES.TEXT_NATIVE_SOURCES
RU_NATIVE_SOURCES = _NATIVE_SOURCES.RU_NATIVE_SOURCES
SYSTEM_NATIVE_SOURCES = _NATIVE_SOURCES.SYSTEM_NATIVE_SOURCES
UI_INSTRUMENTATION_SOURCES = _NATIVE_SOURCES.UI_INSTRUMENTATION_SOURCES
NAME_NATIVE_SOURCES = _NATIVE_SOURCES.NAME_NATIVE_SOURCES
TEXTURE_LABEL_NATIVE_SOURCES = _NATIVE_SOURCES.TEXTURE_LABEL_NATIVE_SOURCES
BATTLE_NATIVE_SOURCES = _NATIVE_SOURCES.BATTLE_NATIVE_SOURCES
HD_NATIVE_SOURCES = _NATIVE_SOURCES.HD_NATIVE_SOURCES
HD_SAMPLING_SOURCE = _NATIVE_SOURCES.HD_SAMPLING_SOURCE
SLICE_NATIVE_SOURCES = _NATIVE_SOURCES.SLICE_NATIVE_SOURCES
GAME_DATA_NATIVE_SOURCES = _NATIVE_SOURCES.GAME_DATA_NATIVE_SOURCES
HOST_SUPPORT_HEADERS = _NATIVE_SOURCES.HOST_SUPPORT_HEADERS
ADX_SOURCES = _NATIVE_SOURCES.ADX_SOURCES
native_profile_sources = _NATIVE_SOURCES.native_profile_sources

TEXTURE_LABEL_RECEIPT = 'at1-texture-label-instrumentation.json'
TEXTURE_LABEL_PROFILE = 'config/game-bindings/slps-25604-texture-labels.json'
TEXTURE_LABEL_TOOLS = ('tools/instrument_texture_label_units.py', 'tools/build_native_labels.py',
                       'tools/instrument_text_units.py', 'tools/artonelico_resources.py',
                       'tools/extract_texture_localization.py', TEXTURE_LABEL_PROFILE,
                       'localization/ru-opening/menu-labels.json',
                       'localization/ru-opening/typeface/DaysOne-Regular.ttf',
                       'localization/ru-opening/typeface/OFL.txt')
# Known composition helpers only. Read the bundled consumer bytes: historical
# self-contained producers must not acquire today's lazy-import dependencies.
COMPOSITION_IMPORTS = {
    'instrument_fmv_units': ('instrument_widescreen_units',),
    'instrument_movie_file_units': ('instrument_fastboot_units',),
    'instrument_controller_units': ('instrument_fastboot_units',),
    'instrument_card_units': ('instrument_controller_units', 'instrument_fastboot_units'),
    'instrument_scene_units': ('instrument_widescreen_units',),
    'instrument_texture_label_units': ('instrument_ui_text_units', 'instrument_name_text_units', 'instrument_widescreen_units'),
    'instrument_name_text_units': ('compile_native_text_overlay', 'compile_native_ui_text', 'instrument_text_units',
                                 'instrument_recipe_pointer_units', 'instrument_widescreen_units', 'instrument_ui_text_units'),
    'instrument_ui_text_units': ('compile_native_text_overlay', 'instrument_text_units', 'game_source_bindings',
                               'instrument_battle_pointer_units', 'instrument_pointer_units', 'instrument_recipe_pointer_units', 'instrument_widescreen_units'),
    'instrument_recipe_pointer_units': ('instrument_fastboot_units', 'instrument_pointer_units', 'instrument_dialogue_pointer_units', 'instrument_widescreen_units'),
    'instrument_pointer_units': ('instrument_dialogue_pointer_units',),
    'instrument_dialogue_pointer_units': ('instrument_fastboot_units',),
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

SLICE_RECEIPTS = {'resource': 'at1-resource-instrumentation.json', 'audio': 'at1-audio-instrumentation.json'}
SLICE_FORMATS = {'resource': 'at1-resource-aot-output-v1', 'audio': 'at1-audio-native-block-v8'}
SLICE_STEMS = {'resource': 'at1_native_resources', 'audio': 'at1_native_music'}
CURSOR_FILES = tuple('assets/cursors/at1-crystal-' + str(size) + '.rgba' for size in (32, 48, 64))


def includes_native_header(source: bytes, name: str) -> bool:
    source = re.sub(rb'/\*.*?\*/', b'', source, flags=re.S)
    return bool(re.search(rb'(?m)^[ \t]*#[ \t]*include[ \t]*[<"](?:[^>"\r\n]*/)?'
                          + re.escape(name.encode()) + rb'[>"]', source))


def host_support_sources(runtime: Path, bound: dict | None = None, canonical: dict | None = None) -> dict:
    """Shared host headers do not activate optional game UI or desktop hooks."""
    selected = {}
    cmake = runtime / 'CMakeLists.txt'
    cmake_source = cmake.read_text() if cmake.is_file() else ''
    project = Path(__file__).resolve().parents[1]

    def consumer_path(consumer):
        if consumer.startswith('native/'):
            if _NATIVE_SOURCES.direct_cmake_source(consumer) not in cmake_source:
                return None
            return project / consumer
        return runtime / consumer

    for name, consumers in HOST_SUPPORT_HEADERS.items():
        public, former = 'native/' + name, 'runtime/include/' + name
        path = runtime / former
        if (path.exists() or path.is_symlink() or former in (bound or {}) or public in (canonical or {})
                or _NATIVE_SOURCES.direct_cmake_source(public) in cmake_source
                or any(source is not None and source.is_file() and
                       includes_native_header(source.read_bytes(), name)
                       for source in map(consumer_path, consumers))):
            selected[public] = public
    return selected


def validate_native_sources(runtime: Path, *, ui_text_hooks: bool = False,
                            name_text_hooks: bool = False, battle_pointer_hooks: bool = False,
                            texture_label_hooks: bool = False) -> dict:
    """Validate selected unit-test groups or the complete production profile."""
    complete = ui_text_hooks and name_text_hooks and battle_pointer_hooks and texture_label_hooks
    cmake = runtime / 'CMakeLists.txt'
    cmake_source = cmake.read_text() if cmake.is_file() else ''
    names = name_text_hooks or any(
        _NATIVE_SOURCES.direct_cmake_source(public) in cmake_source if public == path
        else (runtime / path).exists() or (runtime / path).is_symlink()
        for public, path in NAME_NATIVE_SOURCES.items())
    ru = ui_text_hooks or names or any((runtime / name).exists() or (runtime / name).is_symlink()
                                      for name in native_mirrors(*(Path(p).name for p in RU_NATIVE_SOURCES)).values()
                                      if Path(name).name not in HOST_SUPPORT_HEADERS)
    labels = texture_label_hooks or any((runtime / name).exists() or (runtime / name).is_symlink()
                                        for name in native_mirrors(*(Path(p).name for p in TEXTURE_LABEL_NATIVE_SOURCES)).values()
                                        if Path(name).name not in HOST_SUPPORT_HEADERS)
    ru = ru or any(_NATIVE_SOURCES.direct_cmake_source(public) in cmake_source
                   for public in (*TEXT_NATIVE_SOURCES, *RU_NATIVE_SOURCES)
                   if Path(public).name not in HOST_SUPPORT_HEADERS)
    if 'runtime/src/at1_game_data_pak.cpp' in cmake_source:
        raise ValueError('retired AT1PAK runtime consumer; use component game-data sources')
    component_cmake = _NATIVE_SOURCES.direct_cmake_source('native/at1_game_data_layout.cpp') in cmake_source
    labels = labels or _NATIVE_SOURCES.direct_cmake_source('native/at1_texture_labels.cpp') in cmake_source
    system_source = runtime / 'runtime/src/system.cpp'
    labels = labels or (system_source.is_file() and 'at1_texture_labels' in system_source.read_text())
    bridge_consumer = runtime / 'runtime/src/render/gpu/hwdraw.cpp'
    system = (ui_text_hooks or labels or _NATIVE_SOURCES.direct_cmake_source('native/at1_system_menu.cpp') in cmake_source
              or (bridge_consumer.is_file() and includes_native_header(bridge_consumer.read_bytes(), 'at1_native_ui_bridge.hpp'))
              or any((runtime / name).exists() or (runtime / name).is_symlink()
                     for name in native_mirrors(*(Path(p).name for p in SYSTEM_NATIVE_SOURCES)).values()
                     if Path(name).name not in HOST_SUPPORT_HEADERS))
    hd = complete or any((runtime / name).exists() or (runtime / name).is_symlink()
             for name in HD_NATIVE_SOURCES.values() if '/at1_hd_' in name)
    battle = battle_pointer_hooks or any(
        _NATIVE_SOURCES.direct_cmake_source(public) in cmake_source if public == path
        else (runtime / path).exists() or (runtime / path).is_symlink()
        for public, path in BATTLE_NATIVE_SOURCES.items())
    game_data = (complete or component_cmake or (runtime / 'host/game_data_boot.hpp').is_file()
                 or any((runtime / name).exists() or (runtime / name).is_symlink()
                        for name in GAME_DATA_NATIVE_SOURCES.values()))
    settings = (complete or _NATIVE_SOURCES.direct_cmake_source('native/at1_player_settings.hpp') in cmake_source
                or any((runtime / name).exists() or (runtime / name).is_symlink()
                       for name in ('host/at1_player_settings.hpp', 'host/settings.hpp')))
    slices = complete or any(
        _NATIVE_SOURCES.direct_cmake_source(public) in cmake_source if public == path
        else (runtime / path).exists() or (runtime / path).is_symlink()
        for public, path in SLICE_NATIVE_SOURCES.items())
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
               **({'native/at1_player_settings.hpp': 'native/at1_player_settings.hpp'} if settings else {})}
    if complete:
        _NATIVE_SOURCES.check_project_mirrors(project)
        sources = native_profile_sources()
        for name in _NATIVE_SOURCES.SCENE_CAMERA_HEADERS:
            _NATIVE_SOURCES._file(runtime, name)
        for public in _NATIVE_SOURCES.DIRECT_NATIVE_SOURCES:
            result[public] = digest(_NATIVE_SOURCES.direct_native_source(project, runtime, cmake_source, public))
    if 'native/at1_ui_layout_data.hpp' in sources:
        ui_layout_tools().check_generated(project, runtime)
    for public, staged in sources.items():
        if public == staged:
            result[public] = digest(_NATIVE_SOURCES.direct_native_source(project, runtime, cmake_source, public))
            continue
        canonical, path = project / public, runtime / staged
        for candidate in (canonical, path):
            if not candidate.is_file() or any(p.is_symlink() for p in (candidate, *candidate.parents)):
                raise ValueError('canonical native/runtime source missing or symlink: ' + str(candidate))
        result[public] = digest(canonical)
        if digest(path) != result[public]:
            raise ValueError('canonical native/runtime source mismatch: ' + staged)
    if slices:
        resource_profile(project).validate_manifest(project)
        for name in (*(path for public, path in SLICE_NATIVE_SOURCES.items() if public != path), *ADX_SOURCES):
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

    if hd and any(name not in cmake_source for name in
                  ('runtime/src/render/gpu/at1_hd_textures.cpp', 'runtime/src/render/gpu/hwdraw.wgsl')):
        raise ValueError('native HD source absent from runtime CMake consumer')
    return result


def validate_pointer_sources(runtime: Path, transformed: dict, *, mode: str = 'pointer',
                             project: Path | None = None) -> dict:
    """Authenticate the actual direct C++ and runtime header inputs."""
    project = project or Path(__file__).resolve().parents[1]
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
    cmake = (runtime / 'CMakeLists.txt').read_text() if (runtime / 'CMakeLists.txt').is_file() else ''
    for public, staged in expected.items():
        path = (_NATIVE_SOURCES.direct_native_source(project, runtime, cmake, public)
                if public == staged else runtime / staged)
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
    result, format_id = helper.RESULT, helper.FORMAT
    hooks = native.get(mode+'_hooks')
    path = generated / result
    if (not isinstance(hooks, dict) or mode != 'authored_effect'
            or native.get('build_profile') != 'at1-native-pc-v1'):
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
        selected = helper.PRODUCTION
        if record.get('slice') != selected or set(units) != helper.units_for(selected):
            raise ValueError('authored effect selected slice drift')
        asset_script = project / 'tools/instrument_effect_asset_units.py'
        if hooks.get('asset_instrumenter') != file_binding(asset_script):
            raise ValueError('authored effect asset instrumenter binding drift')
        if hooks.get('glyph_instrumenter') != file_binding(project / 'tools/instrument_glyph_cache_units.py'):
            raise ValueError('authored glyph instrumenter binding drift')
        if hooks.get('hse_screen_instrumenter') != file_binding(project / 'tools/instrument_hse_screen_writers.py'):
            raise ValueError('authored HSE screen instrumenter binding drift')
        if hooks.get('hse_timeline_instrumenter') != file_binding(project / 'tools/instrument_hse_timeline.py'):
            raise ValueError('authored HSE timeline instrumenter binding drift')
        if hooks.get('hse_pose_instrumenter') != file_binding(project / 'tools/instrument_hse_pose.py'):
            raise ValueError('authored HSE pose instrumenter binding drift')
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
            for name in _NATIVE_SOURCES.AUDIO_PROJECT_ADAPTERS:
                adapters['native/'+name] = canonical.get('native/'+name)
            for name in _NATIVE_SOURCES.AUDIO_RUNTIME_ADAPTERS:
                adapters['upstream/runtime/'+name] = digest(_NATIVE_SOURCES._file(runtime, name))
        if mode=='resource':
            adapters = resource_profile(project).adapter_sources(project, runtime)
        if record.get('adapter_sources') != adapters or None in adapters.values():
            raise ValueError('native slice adapter source drift: '+mode)
        for name, value in adapters.items():
            if name.startswith('upstream/runtime/'):
                staged = name.removeprefix('upstream/runtime/')
                if digest(_NATIVE_SOURCES._file(runtime, staged)) != value:
                    raise ValueError('native slice runtime source drift: '+name)
                continue
            if digest(project/name) != value:
                raise ValueError('native slice canonical source drift: '+name)
            if name in SLICE_NATIVE_SOURCES and canonical.get(name) != value:
                raise ValueError('native slice canonical receipt drift: '+name)
            if name in SLICE_NATIVE_SOURCES:
                staged = SLICE_NATIVE_SOURCES[name]
                if staged != name and digest(runtime/staged) != value:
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
            or native.get('build_profile') == 'at1-native-pc-v1'):
        if previous is None:
            raise ValueError('authored effect has no authenticated predecessor')
        previous, result['authored_effect'] = qualify_authored_transition(generated,native,previous,project)
    if 'texture_label_hooks' in native:
        validate_texture_label_receipt(generated, runtime, native, project)
        path = generated / TEXTURE_LABEL_RECEIPT
        record = json.loads(path.read_text())
        if record['input']['files'] != previous:
            raise ValueError('native slice transform chain drift: texture_label')
        previous = {**record['files'], TEXTURE_LABEL_RECEIPT: digest(path)}
    previous = qualify_screen_transition(generated,native,previous,project)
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
    return record.get('format') == 'at1-texture-label-unit-output-v3' and 'hooks' not in record and record.get('source_bindings') == {
        'caption_draw': 'unit_0005.cpp', 'startup': 'unit_0006.cpp',
    }


def qualify_screen_transition(generated: Path, native: dict, previous: dict, project: Path) -> dict:
    """Authenticate the final source-value transition over the full prior tree."""
    filename = 'at1-screen-instrumentation.json'
    path = generated / filename
    hooks = native.get('screen_hooks')
    if hooks is None:
        if native.get('build_profile') == 'at1-native-pc-v1':
            raise ValueError('native screen source stage is mandatory for the native PC profile')
        if path.exists() or path.is_symlink():
            raise ValueError('native screen receipt without producer metadata')
        return previous
    script = project / 'tools/instrument_screen_units.py'
    if not isinstance(hooks, dict) or not path.is_file() or path.is_symlink():
        raise ValueError('native screen producer missing or invalid')
    same_binding({k:v for k,v in hooks.get('script',{}).items() if k!='path'}, file_binding(script),
                 'native screen instrumenter')
    same_binding({k:v for k,v in hooks.get('receipt',{}).items() if k!='path'}, file_binding(path),
                 'native screen receipt')
    spec = importlib.util.spec_from_file_location('_at1_screen_sources', script)
    helper = importlib.util.module_from_spec(spec)
    search = sys.path[:]
    try:
        sys.path.insert(0,str(script.parent));spec.loader.exec_module(helper)
    finally:
        sys.path[:] = search
    record = json.loads(path.read_text())
    inputs, outputs = record.get('input',{}).get('files'), record.get('files')
    if (record.get('format')!='at1-screen-unit-output-v1' or
            record.get('instrumenter_sha256')!=digest(script) or
            record.get('input',{}).get('elf_sha256')!=native.get('elf_sha256') or
            record.get('module_sources')!=helper.module_sources(project) or
            inputs!=previous or not isinstance(outputs,dict) or set(outputs)!=set(inputs)):
        raise ValueError('native screen source/ELF/transition binding drift')
    raw = hooks.get('raw_inputs',{}).get('generated_files',{})
    if {n:b.get('sha256') for n,b in raw.items()} != {n:h for n,h in inputs.items() if Path(n).suffix in CPP_SUFFIXES}:
        raise ValueError('native screen raw input receipt drift')
    return {**outputs,filename:digest(path)}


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
    mappings = {**TEXTURE_LABEL_NATIVE_SOURCES, 'native/at1_native_ui.hpp': 'native/at1_native_ui.hpp'}
    canonical = native.get('canonical_native_sources', {})
    expected = {name: canonical.get(name) for name in mappings}
    staged = {mirror: expected[name] for name, mirror in mappings.items()}
    if None in expected.values() or record.get('module_sources') != expected or hooks.get('staged_module_sources') != staged:
        raise ValueError('texture-label producer module inventory drift')
    for name, mirror in mappings.items():
        for source in ((project / name,) if name == mirror else (project / name, runtime / mirror)):
            if not source.is_file() or source.is_symlink() or digest(source) != expected[name]:
                raise ValueError('texture-label canonical/runtime source drift: ' + name)
    inputs, outputs = record.get('input', {}).get('files', {}), record.get('files', {})
    if not inputs or set(inputs) != set(outputs):
        raise ValueError('texture-label generated inventory drift')
    raw = hooks.get('raw_inputs', {}).get('generated_files', {})
    if {n: b.get('sha256') for n, b in raw.items()} != {n: h for n, h in inputs.items() if Path(n).suffix in CPP_SUFFIXES}:
        raise ValueError('texture-label raw input receipt drift')
    expected_files = qualify_screen_transition(generated,native,
        {**outputs,TEXTURE_LABEL_RECEIPT:digest(path)},project)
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
    # The retail ELF contains hundreds of bounded absolute-address switches.
    # Discover proved tables automatically; the two observed battle sites are
    # mandatory regression anchors, not the discovery roster. Keep the opt-in
    # scoped to the exact retail executable rather than arbitrary overlays.
    if elf_sha256 == '2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15':
        return ('--discover-indexed-jump-tables', '--indexed-jump-table', '24f8e8',
                '--indexed-jump-table', '26c3c8')
    return ()


def winpath(path: Path) -> str:
    return subprocess.check_output(['wslpath', '-w', str(path.resolve())], text=True).strip().replace('\\', '/')


def mapped_windows_command(build: Path, commands: list[list[str]], cmd: str) -> list[str]:
    """Keep configure/build on one owned pushd mapping for their whole sequence."""
    if not commands or any(not command for command in commands):
        raise ValueError('empty mapped Windows command sequence')
    build_unc = winpath(build).replace('/', '\\')
    for value in [build_unc] + [item for command in commands for item in command]:
        if any(c in value for c in ' \t"&|<>^!()'):
            raise ValueError('mapped Windows build requires workspace paths without shell metacharacters')
    shell_command = ('pushd ' + build_unc + ' && (' + ' && '.join(' '.join(command) for command in commands)
                     + ') & set AT_BUILD_RC=!errorlevel! & popd & exit /b !AT_BUILD_RC!')
    return [cmd, '/d', '/v:on', '/c', shell_command]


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


def game_inputs(generated: Path, runtime: Path, original_source: dict | None = None, *,
                native_root: Path | None = None, original_native_headers: dict | None = None) -> dict:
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
    native_root = native_root or Path(__file__).resolve().parents[1] / 'native'
    original_native_headers = original_native_headers or {}

    def read_native(name):
        if name not in contents:
            path = native_root / name.removeprefix('native/')
            if revision is not None and name not in original_native_headers:
                contents[name] = None
            else:
                if path.is_symlink() or not path.resolve().is_relative_to(native_root.resolve()):
                    raise ValueError('native header escapes its directory: ' + name)
                data = path.read_bytes() if path.is_file() else None
                if revision is not None and (data is None or
                        {'size': len(data), 'sha256': hashlib.sha256(data).hexdigest()} != original_native_headers[name]):
                    raise ValueError('original native header unavailable/content drift: ' + name)
                contents[name] = data
        return contents[name]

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

    # A legacy runtime with no native include directory cannot resolve a
    # missing header from today's checkout. Authenticate the historical CMake
    # graph too when its receipt actually binds canonical project headers.
    cmake = (read_runtime('CMakeLists.txt') or b'') if (
        revision is None or any(name.startswith('native/') for name in original_native_headers)) else b''
    native_include = bool(re.search(rb'target_include_directories\s*\(\s*ps2runtime\s+[^)]*"\$\{AT1_NATIVE_SOURCE_DIR\}"', cmake))
    pending = [('generated', name) for name in files]
    visited, headers = set(), {}
    while pending:
        kind, name = pending.pop()
        if (kind, name) in visited:
            continue
        visited.add((kind, name))
        data = (files[name].read_bytes() if kind == 'generated' else
                read_native(name) if kind == 'native' else read_runtime(name))
        sha256 = hashlib.sha256(data).hexdigest()
        binding = {'size': len(data), 'sha256': sha256}
        (generated_binding if kind == 'generated' else headers)[name] = binding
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
                          ('generated', quoted), ('runtime', 'runtime/include/' + quoted),
                          ('runtime', 'engine/include/' + quoted), ('native', 'native/' + quoted)]
            for location, candidate in candidates:
                candidate = posixpath.normpath(candidate)
                if location == 'generated':
                    exists = candidate in files
                elif location == 'native':
                    exists = native_include and candidate.startswith('native/') and read_native(candidate) is not None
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
                          compiler_windows: str, target: str, profile_windows: str | None = None,
                          native_windows: str | None = None) -> dict:
    """Capture actual flags, normalizing bound source/profile staging paths."""
    units = {}
    generated_windows = generated_windows.replace('\\', '/').rstrip('/')
    include_windows = include_windows.replace('\\', '/').rstrip('/')
    engine_include = posixpath.dirname(posixpath.dirname(include_windows)) + '/engine/include'
    prefix = generated_windows + '/'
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
            item = item.replace(engine_include, '$ENGINE_INCLUDE')
            if native_windows:
                item = item.replace(native_windows.replace('\\', '/'), '$NATIVE_INCLUDE')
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
        recorded = prior_receipt.get('game_inputs')
        if not isinstance(recorded, dict) or not all(
                isinstance(recorded.get(key), dict) for key in ('generated_files', 'runtime_headers')):
            raise ValueError('missing/invalid recorded game input binding')
        current = game_inputs(generated, runtime)
        if not allow_cpp_delta:
            # Matching every generated file lets us reconstruct the original
            # include closure without keeping the old build's temporary tree.
            same_binding(current['generated_files'], recorded['generated_files'], 'generated source/header file set or bytes')
        original = game_inputs(old_generated if allow_cpp_delta else generated, runtime, source,
                               original_native_headers=recorded['runtime_headers'])
        if not allow_cpp_delta:
            same_binding(current['runtime_headers'], original['runtime_headers'], 'original compile-time runtime header closure')
        same_binding(original, recorded, 'recorded game input binding')
        rebuilt, reused = [], []
        if allow_cpp_delta:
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
FMV_PRODUCER_HEADERS = ('runtime/include/at1_fmv_hooks.hpp', 'runtime/include/at1_fmv_frame.hpp')
NATIVE_API_TRANSFORMS = frozenset(('fastboot', 'pointer', 'dialogue_pointer', 'recipe_pointer',
                                   'controller', 'card', 'movie_file', 'menu_keyboard', 'battle_pointer', 'save_backgrounds', 'screen'))
NATIVE_TRANSFORMS = (
    ('text', 'at1-text-instrumentation.json'),
    ('fastboot', 'fastboot-hooks-receipt.json'),
    ('widescreen', 'at1-widescreen-instrumentation.json'),
    ('fmv', 'at1-fmv-instrumentation.json'),
    ('movie_file', 'at1-movie-file-instrumentation.json'),
    ('controller', 'at1-controller-instrumentation.json'),
    ('card', 'at1-card-instrumentation.json'),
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
    ('screen', 'at1-screen-instrumentation.json'),
)


def run_native_stage(mode, script, source, output, elf, receipt_name, binding, run, *,
                     runtime=None, cache=None):
    """Materialize one mandatory producer's current sources, receipt and CLI binding."""
    result = output / receipt_name

    def produce():
        if mode in NATIVE_API_TRANSFORMS:
            options = {'desktop_modal': True} if mode in ('pointer', 'recipe_pointer') else {}
            if mode in ('controller', 'card', 'movie_file'):
                options = {'runtime': runtime}
            record = apply_api_transform(script, source, output, elf, **options)
            if mode in ('controller', 'card', 'movie_file', 'battle_pointer', 'menu_keyboard', 'save_backgrounds', 'screen'):
                if json.loads(result.read_text()) != record:
                    raise ValueError(mode + ' instrumenter receipt/return mismatch')
            else:
                with result.open('x', encoding='utf-8') as stream:
                    json.dump(record, stream, indent=2)
                    stream.write('\n')
        else:
            common = ['--input', str(source), '--elf', str(elf), '--binding', str(binding)]
            run([sys.executable, str(script), 'snapshot', *common])
            adapter = ['--runtime', str(runtime)] if mode == 'resource' and runtime is not None else []
            run([sys.executable, str(script), 'apply', *common, '--output', str(output), *adapter])

    if cache is None:
        produce()
    else:
        cache.run(mode, source, output, receipt_name, binding, produce)
    return json.loads(result.read_text(encoding='utf-8'))


def publish_player_directory(stage: Path, destination: Path) -> None:
    # Even an empty destination claimed after preflight belongs to its creator.
    # This driver runs under Linux/WSL; use the same no-replace operation as the
    # asset publisher instead of POSIX rename, which can replace an empty dir.
    spec = importlib.util.spec_from_file_location('_at1_publish_fs', Path(__file__).with_name('asset_filesystem.py'))
    fs = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(fs)
    parent = os.open(destination.parent, os.O_RDONLY | os.O_DIRECTORY)
    try:
        fs.rename_new(parent, stage.name, destination.name)
    except OSError as error:
        if error.errno not in (errno.ENOSYS, errno.EOPNOTSUPP, errno.EINVAL):
            raise
        windows_parent = winpath(destination.parent)
        if not re.match(r'^[A-Za-z]:/', windows_parent):
            raise OSError(error.errno, 'Windows build output needs atomic no-replace directory rename',
                          str(destination)) from error
        # DrvFS can reject RENAME_NOREPLACE even on NTFS. Move the same two
        # sibling names through the Windows directory API, which refuses an
        # existing destination. Resolve only the parent, never a competing name.
        from windows_toolchain import powershell_command
        environment = dict(os.environ, AT1_PUBLISH_STAGE=posixpath.join(windows_parent, stage.name),
                           AT1_PUBLISH_DESTINATION=posixpath.join(windows_parent, destination.name))
        names = ('AT1_PUBLISH_STAGE', 'AT1_PUBLISH_DESTINATION')
        inherited = [item for item in environment.get('WSLENV', '').split(':')
                     if item and item.split('/')[0] not in names]
        environment['WSLENV'] = ':'.join([*inherited, *(name + '/w' for name in names)])
        command = "$ErrorActionPreference='Stop'; [IO.Directory]::Move($env:AT1_PUBLISH_STAGE,$env:AT1_PUBLISH_DESTINATION)"
        try:
            subprocess.run([powershell_command(), '-NoProfile', '-NonInteractive', '-Command', command],
                           check=True, env=environment)
        except subprocess.CalledProcessError as move_error:
            if os.path.lexists(destination) and stage.is_dir():
                raise FileExistsError(errno.EEXIST, os.strerror(errno.EEXIST), str(destination)) from move_error
            raise
    finally:
        os.close(parent)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--runtime', type=Path, required=True)
    parser.add_argument('--translator', type=Path, required=True)
    parser.add_argument('--elf', type=Path, required=True)
    parser.add_argument('--generated', type=Path, required=True)
    parser.add_argument('--destination', type=Path, required=True)
    parser.add_argument('--sdk-root', type=Path, default=os.environ.get('AT1_SDK_ROOT'),
                        help='Windows toolchain SDK root (or AT1_SDK_ROOT)')
    parser.add_argument('--cmd', default=os.environ.get('AT1_WINDOWS_CMD') or shutil.which('cmd.exe'),
                        help='Windows command interpreter (or AT1_WINDOWS_CMD / cmd.exe on PATH)')
    parser.add_argument('--jobs', type=int, help='compiler workers (default: available CPU/memory budget)')
    optimization_tools = build_optimization_tools()
    optimization_tools.add_arguments(parser)
    parser.add_argument('--cache-dir', type=Path,
                        help='persistent build cache (default: SDK_ROOT/at1-build-cache)')
    parser.add_argument('--no-build-cache', action='store_true',
                        help='disable the persistent Ninja workspace; build in fresh AGENT_OBJ_DIR')
    parser.add_argument('--source-binding', type=Path, help='exact reviewed private-runtime patch manifest')
    caches = parser.add_mutually_exclusive_group()
    caches.add_argument('--game-cache', type=Path, metavar='PRIOR_BUILD_DIR',
                        help='require and reuse compatible libps2game.a; refuse invalid or changed cache inputs')
    caches.add_argument('--game-cache-patch', type=Path, metavar='PRIOR_BUILD_DIR',
                        help='require compatible archive and compile changed units; refuse invalid or missing patch inputs')
    args = parser.parse_args()
    if args.sdk_root is None or not args.sdk_root.is_dir():
        parser.error('Windows SDK root is unavailable; supply --sdk-root or AT1_SDK_ROOT')
    if not args.cmd or not (Path(args.cmd).is_file() or shutil.which(args.cmd)):
        parser.error('cmd.exe is unavailable; supply --cmd or AT1_WINDOWS_CMD')
    for key in ('AGENT_RUN_DIR', 'AGENT_OUT_DIR', 'AGENT_OBJ_DIR'):
        value = os.environ.get(key)
        if not value or not Path(value).is_dir():
            parser.error(f'{key} must name an existing isolated working directory')
    try:
        workspace_tools = build_workspace_tools()
        args.jobs = workspace_tools.default_jobs(args.jobs)
        optimization = optimization_tools.Optimization.from_arguments(args)
    except (ValueError, OSError) as error:
        parser.error(str(error))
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
    # package_port requires the whole Windows runtime payload to produce a PLAYER.
    runtime_dlls = [deps / 'sdl2/bin/SDL2.dll']
    runtime_dlls.extend(compiler_dir / name for name in ('libc++.dll', 'libunwind.dll', 'libwinpthread-1.dll'))
    for path in (compiler, cmake, ninja, *runtime_dlls):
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
    hal_script = Path(__file__).with_name('build_vulkan_hal.py')
    hal_spec = importlib.util.spec_from_file_location('_at1_hal_build', hal_script)
    hal = importlib.util.module_from_spec(hal_spec)
    hal_spec.loader.exec_module(hal)
    hal_cache = hal.shared_cache_dir(sdk / 'at1-hal-target')
    vulkan_library = hal.build(project=project, target=hal.WINDOWS_TARGET,
                             target_dir=hal_cache, linker=compiler, jobs=args.jobs)
    receipt['graphics'] = {'implementation': 'at1-vulkan-hal',
                           'library': {'path': str(vulkan_library), **file_binding(vulkan_library)},
                           'cargo_lock_sha256': digest(project / 'native/hal/Cargo.lock'),
                           'sources': hal.source_binding(project)}
    entrypoint_files = (
        'native/port_launcher.cpp', 'native/at1_battle_text.hpp',
        'native/at1_player_settings.hpp', 'native/at1_resource_selection.hpp', 'native/at1_utf8.hpp', 'native/at1_named_text.hpp',
        'upstream/runtime/runtime/src/render/gpu/at1_dds.hpp', 'upstream/runtime/runtime/src/render/gpu/at1_dds_file.hpp',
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
            'environment': 'PS2_NATIVE_TEXTURES', 'backend': 'native-vulkan',
            'source_files': {name: canonical_sources[name]
                             for name in HD_NATIVE_SOURCES}}
    translator = args.translator.resolve(strict=True)
    receipt['translator'] = {'path': str(translator), **file_binding(translator)}
    driver = Path(__file__).resolve()
    receipt['build_driver'] = {'path': str(driver), **file_binding(driver)}
    # One production profile: the ordered native producer chain is part of
    # every executable. Source instrumentation is separate from user choices
    # such as language, opening skip and display aspect ratio.
    transform_order = list(NATIVE_TRANSFORMS)
    transforms = [(mode, hook_script(mode), result_name) for mode, result_name in transform_order]
    receipt['build_profile'] = 'at1-native-pc-v1'
    for mode, script, _ in transforms:
        receipt[mode + '_hooks'] = {'script': {'path': str(script), **file_binding(script)},
                                   'interpreter': {'path': sys.executable, **file_binding(Path(sys.executable))}}
        if mode == 'texture_label':
            receipt[mode + '_hooks']['source_files'] = texture_label_source_files(driver.parents[1])
        if mode == 'authored_effect':
            receipt[mode + '_hooks']['asset_instrumenter'] = file_binding(hook_script('effect_asset'))
            receipt[mode + '_hooks']['glyph_instrumenter'] = file_binding(hook_script('glyph_cache'))
            receipt[mode + '_hooks']['hse_screen_instrumenter'] = file_binding(driver.parent / 'instrument_hse_screen_writers.py')
            receipt[mode + '_hooks']['hse_timeline_instrumenter'] = file_binding(driver.parent / 'instrument_hse_timeline.py')
            receipt[mode + '_hooks']['hse_pose_instrumenter'] = file_binding(driver.parent / 'instrument_hse_pose.py')
    if any(n in canonical_sources for n in SLICE_NATIVE_SOURCES):
        receipt['resource_manifest'] = resource_manifest_binding()
    if args.game_cache_patch is not None:
        receipt['archiver'] = {'path': str(ar), **file_binding(ar)}
    started = time.monotonic()
    receipt['jobs'] = args.jobs
    receipt['timings'] = {}
    workspace_stack = ExitStack()

    def write_run_receipt() -> None:
        receipt['elapsed_seconds'] = round(time.monotonic() - started, 3)
        (out / 'build-receipt.json').write_text(json.dumps(receipt, indent=2) + '\n')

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
        command = mapped_windows_command(workdir if workdir is not None else build, list(commands), args.cmd)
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
        # A checked full game archive also works with the incremental runtime
        # object cache. Archive patching still compiles delta objects in isolation.
        persistent = not args.no_build_cache and args.game_cache_patch is None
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
        generation_started = time.monotonic()
        receipt['translation_cache'] = workspace_tools.translate_raw(
            translator, elf, entries, retail_aot_args(source_hash), raw, run,
            cache=workspace.root / 'raw-translation' if persistent else None)
        stage_cache = (workspace_tools.TransformCache(workspace.root / 'native-stages', project, runtime, elf)
                       if persistent else None)
        stage = raw
        for index, (mode, script, result_name) in enumerate(transforms):
            # The text instrumenter's flat inventory reads EVERY file. Never
            # transform in place or mutate a stage after the next snapshot.
            result = generated if index == len(transforms) - 1 else Path(os.environ['AGENT_OBJ_DIR']) / (mode + '-generated')
            raw_inputs = game_inputs(stage, runtime)
            binding = None if mode in NATIVE_API_TRANSFORMS else out / (mode + '-hooks-binding.json')
            transformed = run_native_stage(mode, script, stage, result, elf, result_name, binding,
                                           run, runtime=runtime, cache=stage_cache)
            if mode in NATIVE_API_TRANSFORMS:
                if mode == 'controller':
                    modules = ('native/at1_native_controller.cpp', 'native/at1_native_controller.hpp')
                    adapters = ('runtime/src/iop/sio2.cpp', 'runtime/src/iop/sio2.hpp')
                    expected = {name: canonical_sources[name] for name in modules}
                    expected.update({'upstream/runtime/' + name: source['source_files'][name] for name in adapters})
                    same_binding(transformed.get('module_sources', {}), expected, 'controller module source binding')
                if mode == 'card':
                    modules = ('native/at1_card_service.cpp', 'native/at1_card_service.hpp')
                    adapter_names = ('sio2.cpp', 'sio2.hpp', 'card_filesystem.cpp', 'card_filesystem.hpp')
                    adapters = ('runtime/src/iop/' + name for name in adapter_names)
                    expected = {name: canonical_sources[name] for name in modules}
                    expected.update({'upstream/runtime/' + name: source['source_files'][name] for name in adapters})
                    same_binding(transformed.get('module_sources', {}), expected, 'card module source binding')
                if mode == 'movie_file':
                    modules = ('native/at1_movie_file.cpp', 'native/at1_movie_file.hpp')
                    adapters = ('runtime/src/disc.cpp', 'runtime/include/ps2/disc.hpp')
                    expected = {name: canonical_sources[name] for name in modules}
                    expected.update({'upstream/runtime/' + name: source['source_files'][name] for name in adapters})
                    same_binding(transformed.get('module_sources', {}), expected, 'movie file module source binding')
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
                        save_header: canonical_sources[save_header]}
                if mode in ('pointer', 'recipe_pointer'):
                    execution = 'instrument(source, destination, elf, desktop_modal=True)'
                elif mode in ('controller', 'card', 'movie_file'):
                    execution = 'instrument(source, destination, elf, runtime=runtime)'
                else:
                    execution = 'instrument(source, destination, elf)'
                receipt[mode + '_hooks']['execution'] = execution
            else:
                receipt[mode + '_hooks']['binding'] = {'path': str(generated / binding.name), **file_binding(binding)}
                if mode in ('ui_text', 'name_text', 'texture_label'):
                    if mode == 'ui_text':
                        sources = UI_INSTRUMENTATION_SOURCES
                        expected = {name: canonical_sources[name] for name in sources}
                    elif mode == 'texture_label':
                        sources = {**TEXTURE_LABEL_NATIVE_SOURCES, **SYSTEM_NATIVE_SOURCES}
                        expected = {name: canonical_sources[name] for name in (
                            'native/at1_native_ui.hpp', *TEXTURE_LABEL_NATIVE_SOURCES,
                        )}
                    else:
                        sources = NAME_NATIVE_SOURCES
                        expected = {name: canonical_sources[name] for name in sources}
                    label = {'ui_text': 'UI', 'name_text': 'Name', 'texture_label': 'Texture label'}[mode]
                    same_binding(transformed.get('module_sources', {}), expected,
                                 label+' module source binding')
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
        if stage_cache is not None:
            stage_cache.verify()
            receipt['native_stage_cache_hits'] = stage_cache.hits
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
        if persistent:
            compile_project = workspace.source
            compile_runtime = workspace.source / 'upstream/runtime'
            compile_generated = workspace.generated
            sync_started = time.monotonic()
            synced = {
                'runtime': workspace_tools.sync_tree(runtime, compile_runtime, names=source['source_files']),
                'native': workspace_tools.sync_tree(project / 'native', compile_project / 'native',
                    names=(p.relative_to(project / 'native').as_posix()
                           for p in (project / 'native').rglob('*')
                           if p.is_file() and 'target' not in p.relative_to(project / 'native').parts
                           and '__pycache__' not in p.parts)),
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
                     '-DAT1_HAL_LIBRARY=' + winpath(vulkan_library),
                     '-DSDL2_DIR=' + winpath(deps / 'sdl2/lib/cmake/SDL2')]
        configure.append('-DAT1_NATIVE_SOURCE_DIR=' + winpath(compile_project / 'native'))
        configure.append('-DPS2_EMBEDDED_PLAYER_SOURCE=' + winpath(compile_project / entrypoint_files[0]))
        configure.extend(optimization.cmake_options(profile_snapshot, winpath))
        if optimization.lto == 'thin':
            configure.extend(('-DCMAKE_AR=' + winpath(ar), '-DCMAKE_RANLIB=' + winpath(ranlib)))
        compile_command = [winpath(cmake), '--build', '.', '--parallel', str(args.jobs), '--target', 'ps2run']
        receipt['mapped_configure'] = configure
        plan = Path(os.environ['AGENT_OBJ_DIR']) / ('delta' if args.game_cache_patch is not None else 'plan')
        plan.mkdir()
        compile_inputs = (winpath(compile_generated), winpath(compile_runtime / 'runtime/include'),
                          winpath(compiler), target, profile_windows, winpath(compile_project / 'native'))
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
                    if (game_compile_commands(delta, *compile_inputs) != compile_binding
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
            if game_compile_commands(imported_plan, *compile_inputs)['units']:
                raise ValueError('CMake did not consume PS2_GAME_LIB; generated game would be recompiled')
            verify_game_import(imported_plan, winpath(game_archive))
            configure = imported
        receipt['timings']['planning_seconds'] = round(time.monotonic() - planning_started, 3)
        compile_started = time.monotonic()
        build_commands = []
        if persistent and not re.match(r'^[A-Za-z]:/', winpath(build)):
            # UNC pushd may assign a different drive on the next invocation.
            # A native Windows volume has a stable drive: retain the CMake
            # cache there, including its compiler detection and probe results.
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
        if persistent and game_inputs(compile_generated, compile_runtime,
                                      native_root=compile_project / 'native') != receipt['game_inputs']:
            raise RuntimeError('staged game/header inputs changed during native compilation')
        if persistent:
            for name, expected in canonical_sources.items():
                if name.startswith('native/') and digest(compile_project / name) != expected:
                    raise RuntimeError('compiled native source changed during compilation: ' + name)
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
        destination.parent.mkdir(parents=True, exist_ok=True)
        # A sibling directory gives us one same-volume rename and the same
        # permissions as a normal build output. Never clean a renamed path.
        payload = destination.parent / ('.at1-build-publish-' + secrets.token_hex(16))
        payload.mkdir()
        publication = workspace_stack.enter_context(ExitStack())
        publication.callback(shutil.rmtree, payload)
        shutil.copy2(build / 'ps2run.exe', payload / 'ArTonelico.exe')
        (payload / 'ArTonelico.exe').chmod(0o755)
        for dll in runtime_dlls:
            shutil.copy2(dll, payload / dll.name)
        for name in receipt.get('cursor_assets', {}):
            (payload / name).parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(project / name, payload / name)
        if 'font_assets' in receipt:
            font_profile_tools().install(project, payload, receipt['font_assets'])
        cache = payload / 'build-cache'
        cache.mkdir()
        shutil.copy2(game_archive, cache / 'libps2game.a')
        shutil.copy2(build / 'libps2runtime.a', cache / 'libps2runtime.a')
        receipt['build_cache'] = {p.name: file_binding(p) for p in cache.iterdir()}
        if prior is not None and receipt['build_cache']['libps2game.a'] != staged_binding:
            raise RuntimeError('validated game archive changed during publication')
        payload_names = ([p.name for p in payload.iterdir() if p.is_file()]
                         + list(receipt.get('cursor_assets', {})) + list(receipt.get('font_assets', {})))
        receipt['payload'] = {name: file_binding(payload / name) for name in payload_names}
        receipt['timings']['validation_publish_seconds'] = round(time.monotonic() - validation_started, 3)
        receipt['status'] = 'built'
        write_run_receipt()
        shutil.copy2(out / 'build-receipt.json', payload / 'build-receipt.json')
        publish_player_directory(payload, destination)
        publication.pop_all()  # transferred; no scratch directory remains to remove
    except BaseException as error:
        receipt['status'] = 'failed'
        receipt['error'] = str(error)
        write_run_receipt()
        raise
    finally:
        workspace_stack.close()
        native_lock.close()
    print('Native Windows runtime:', destination, flush=True)
    return 0


if __name__ == '__main__':
    raise SystemExit(main())











