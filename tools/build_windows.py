#!/usr/bin/env python3
"""Build the game-specific native Windows/SDL2/vulkan executable with shared SDKs.

The Linux translator emits C++, but every shipped object is compiled by Windows
llvm-mingw. A persistent Ninja workspace reuses game and runtime objects between
isolated runs; each invocation still publishes its own source-bound output.
"""
from __future__ import annotations
import argparse
from contextlib import ExitStack, contextmanager
from functools import cache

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
import tempfile
import time


def load_tool(script: Path):
    """Import a sibling tool when this driver itself was loaded by absolute path."""
    if script.is_symlink() or not script.is_file():
        raise ValueError('tool missing/symlink: ' + str(script))
    name = '_at1_' + script.stem
    spec = importlib.util.spec_from_file_location(name, script)
    module = importlib.util.module_from_spec(spec)
    previous = sys.modules.get(name)
    search = sys.path[:]
    try:
        # Dataclass annotations can resolve their module while its body runs.
        sys.modules[name] = module
        sys.path.insert(0, str(script.parent))
        spec.loader.exec_module(module)
    finally:
        sys.path[:] = search
        if previous is None:
            sys.modules.pop(name, None)
        else:
            sys.modules[name] = previous
    return module


def font_profile_tools():
    return load_tool(Path(__file__).with_name('font_profiles.py'))


def ui_layout_tools():
    return load_tool(Path(__file__).with_name('ui_layout.py'))


@cache
def build_workspace_tools():
    return load_tool(Path(__file__).with_name('build_workspace.py'))


@cache
def build_optimization_tools():
    return load_tool(Path(__file__).with_name('build_optimization.py'))


def digest(path: Path) -> str:
    h = hashlib.sha256()
    with path.open('rb') as stream:
        for chunk in iter(lambda: stream.read(4 << 20), b''):
            h.update(chunk)
    return h.hexdigest()


def hook_script(mode: str) -> Path:
    return Path(__file__).resolve().with_name('instrument_' + mode + '_units.py')


@contextmanager
def native_tool_imports(directory):
    """Keep a SOURCE checkout's sibling imports inside that source boundary."""
    names = {path.stem for path in directory.glob('*.py')}
    previous = {name: sys.modules.pop(name) for name in names if name in sys.modules}
    search = sys.path[:]
    try:
        sys.path.insert(0, str(directory))
        yield
    finally:
        sys.path[:] = search
        for name in names:
            sys.modules.pop(name, None)
        sys.modules.update(previous)


def load_native_producer(script):
    return load_tool(script).instrument


def apply_api_transform(script: Path, source: Path, destination: Path, elf: Path, **options) -> dict:
    """Apply a standalone transform through the same producer as the full build."""
    with native_tool_imports(script.parent):
        return load_native_producer(script)(source, destination, elf, **options)


_NATIVE_SOURCES = load_tool(Path(__file__).with_name('native_sources.py'))
input_source_profiles = _NATIVE_SOURCES.input_source_profiles
DESKTOP_NATIVE_SOURCES = _NATIVE_SOURCES.DESKTOP_NATIVE_SOURCES
RECIPE_DESKTOP_NATIVE_SOURCES = _NATIVE_SOURCES.RECIPE_DESKTOP_NATIVE_SOURCES
SYSTEM_NATIVE_SOURCES = _NATIVE_SOURCES.SYSTEM_NATIVE_SOURCES
UI_INSTRUMENTATION_SOURCES = _NATIVE_SOURCES.UI_INSTRUMENTATION_SOURCES
NAME_NATIVE_SOURCES = _NATIVE_SOURCES.NAME_NATIVE_SOURCES
TEXTURE_LABEL_NATIVE_SOURCES = _NATIVE_SOURCES.TEXTURE_LABEL_NATIVE_SOURCES
BATTLE_NATIVE_SOURCES = _NATIVE_SOURCES.BATTLE_NATIVE_SOURCES
HD_NATIVE_SOURCES = _NATIVE_SOURCES.HD_NATIVE_SOURCES
SLICE_NATIVE_SOURCES = _NATIVE_SOURCES.SLICE_NATIVE_SOURCES
GAME_DATA_NATIVE_SOURCES = _NATIVE_SOURCES.GAME_DATA_NATIVE_SOURCES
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
TEXTURE_LABEL_DEPENDENCIES = (
    'tools/aot_stage.py', 'tools/instrument_input_identity.py', 'tools/install_rpk_assets.py',
    'tools/asset_filesystem.py', 'tools/asset_registry.py', 'tools/at1_tim2.py',
    'tools/resource_profile.py', 'tools/native_sources.py', 'config/native-resource-profile.json',
    'tools/at1_lzr.py', 'tools/compile_native_text_overlay.py', 'tools/compile_native_ui_text.py',
    'tools/instrument_ui_text_units.py', 'tools/instrument_name_text_units.py', 'tools/game_source_bindings.py',
    'config/game-bindings/slps-25604-ui.json', 'tools/instrument_recipe_pointer_units.py',
    'tools/instrument_pointer_units.py', 'tools/instrument_dialogue_pointer_units.py',
    'tools/instrument_widescreen_units.py', 'tools/instrument_battle_pointer_units.py',
    'tools/instrument_fastboot_units.py', 'tools/input_source_profiles.py',
)


SLICE_RECEIPTS = {'resource': 'at1-resource-instrumentation.json', 'audio': 'at1-audio-instrumentation.json'}
SLICE_FORMATS = {'resource': 'at1-resource-aot-output-v2', 'audio': 'at1-audio-native-v9'}
SLICE_STEMS = {'resource': 'at1_native_resources', 'audio': 'at1_native_music'}
CURSOR_FILES = tuple('assets/cursors/at1-crystal-' + str(size) + '.rgba' for size in (32, 48, 64))


EMBEDDED_PLAYER_ENTRY = {'format': 'at1-embedded-windows-v1', 'public': 'ArTonelico.exe'}
EMBEDDED_ENTRY_SOURCES = (
    'native/port_launcher.cpp', 'native/at1_battle_text.hpp', 'native/at1_player_settings.hpp',
    'native/at1_resource_selection.hpp', 'native/at1_utf8.hpp', 'native/at1_named_text.hpp',
    'upstream/runtime/runtime/src/render/at1_asset_input.hpp',
    'upstream/runtime/runtime/src/render/gpu/at1_dds.hpp', 'upstream/runtime/runtime/src/render/gpu/at1_dds_file.hpp',
)


def bind_native_sources(project: Path, runtime: Path, mappings: dict) -> dict:
    """Bind canonical sources to the runtime mirrors selected by the consumer."""
    sources = {**mappings, **{p: p for p in _NATIVE_SOURCES.DIRECT_NATIVE_SOURCES}}
    result = {}
    for public, staged in sources.items():
        expected = digest(_NATIVE_SOURCES.source_file(project, public))
        if public != staged and digest(_NATIVE_SOURCES.source_file(runtime, staged)) != expected:
            raise ValueError('canonical native/runtime source mismatch: ' + staged)
        result[public] = expected
    ui_layout_tools().check_generated(project, runtime)
    resource_profile(project).validate_manifest(project)
    return result


def validate_native_sources(runtime: Path) -> dict:
    for name in (*_NATIVE_SOURCES.SCENE_CAMERA_HEADERS, *ADX_SOURCES, 'host/game_data_boot.hpp'):
        _NATIVE_SOURCES.source_file(runtime, name)
    return bind_native_sources(Path(__file__).resolve().parents[1], runtime, native_profile_sources())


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
        expected = DESKTOP_NATIVE_SOURCES
    if set(sources) != set(expected):
        raise ValueError('pointer adapter source binding set drift')
    for public, staged in expected.items():
        path = (_NATIVE_SOURCES.source_file(project, public)
                if public == staged else runtime / staged)
        if not path.is_file() or path.is_symlink() or digest(path) != sources[public]:
            raise ValueError('pointer staged adapter source binding drift: ' + staged)
    return {staged: sources[public] for public, staged in expected.items()}


def resource_profile(project: Path | None = None):
    """Load the reviewed resource generator used by build and export gates."""
    project = project or Path(__file__).resolve().parents[1]
    return load_tool(project / 'tools/resource_profile.py')


def resource_manifest_binding(project: Path | None = None) -> dict:
    project = project or Path(__file__).resolve().parents[1]
    return resource_profile(project).manifest_binding(project)


UI_PROFILE_SOURCE = 'config/game-bindings/slps-25604-ui.json'
UI_PROFILE_VALIDATOR = 'tools/game_source_bindings.py'


def ui_profile_validator():
    # Parse archive/project data with this builder's reviewed validator, never
    # by executing a Python member supplied inside an archive.
    return load_tool(Path(__file__).with_name('game_source_bindings.py'))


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
    project = project or Path(__file__).resolve().parents[1]
    expected = ui_source_profile(project)
    record = read_native_compilation(generated, native, project)['stages']['ui_text']
    if (record.get('source_profile') != expected or
            record.get('input', {}).get('profile_id') != expected['id'] or
            record.get('input', {}).get('profile_sha256') != expected['sha256']):
        raise ValueError('UI source profile/validator binding drift')
    return {'profile': expected, 'sources': {
        name: file_binding(project / name) for name in (UI_PROFILE_SOURCE, UI_PROFILE_VALIDATOR)}}


def validate_pipeline_receipts(generated: Path, runtime: Path, native: dict, project: Path | None = None):
    record = read_native_compilation(generated, native, project)
    return record, record['stages']['texture_label']


def texture_label_tools() -> tuple:
    """All source dependencies of the mandatory native label producer."""
    return (*TEXTURE_LABEL_TOOLS, *TEXTURE_LABEL_DEPENDENCIES)


def texture_label_source_files(project: Path) -> dict:
    result = {name: file_binding(_NATIVE_SOURCES.source_file(project, name)) for name in texture_label_tools()}
    profile = json.loads((project / TEXTURE_LABEL_PROFILE).read_text())
    if profile.get('format') != 'at1-texture-label-binding-v1':
        raise ValueError('texture-label source profile format drift')
    return result


def valid_texture_label_hooks(record):
    return record.get('format') == 'at1-texture-label-unit-output-v3' and 'hooks' not in record and record.get('source_bindings') == {
        'caption_draw': 'unit_0005.cpp', 'startup': 'unit_0006.cpp',
    }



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
        if any(c in value for c in ' \t\r\n"%&|<>^!()'):
            raise ValueError('mapped Windows build requires workspace paths without shell metacharacters')
    shell_command = ('pushd ' + build_unc + ' && (' + ' && '.join(' '.join(command) for command in commands)
                     + ') & set AT_BUILD_RC=!errorlevel! & popd & exit /b !AT_BUILD_RC!')
    return [cmd, '/d', '/v:on', '/c', shell_command]


def source_identity(runtime: Path, binding_path: Path | None) -> dict:
    """Bind the complete current source tree; partial patch receipts are retired."""
    helper = source_tree_binding()
    if binding_path is not None:
        return helper.validate(runtime, binding_path)
    return helper.clean_identity(runtime)


def source_tree_binding():
    return load_tool(Path(__file__).with_name('source_tree_binding.py'))


CPP_SUFFIXES = {'.cpp', '.cc', '.cxx', '.h', '.hh', '.hpp', '.hxx', '.inc', '.inl'}
WINDOWS_TARGET = 'x86_64-w64-windows-gnu'


def file_binding(path: Path) -> dict:
    return {'size': path.stat().st_size, 'sha256': digest(path)}


def same_binding(actual: dict, expected: dict, label: str) -> None:
    if actual != expected:
        missing, extra = sorted(set(expected) - set(actual)), sorted(set(actual) - set(expected))
        changed = sorted(k for k in set(actual) & set(expected) if actual[k] != expected[k])
        raise ValueError(f'{label} drift (missing={missing}, extra={extra}, changed={changed})')


def validate_transform_inputs(receipt: dict) -> None:
    bound = receipt['native_compilation']
    path = Path(bound['path'])
    same_binding(file_binding(path), {key: value for key, value in bound.items() if key != 'path'},
                 'native compilation receipt')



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


def game_inputs(generated: Path, runtime: Path, *, native_root: Path | None = None) -> dict:
    """Bind generated code and its current transitive project includes."""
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
    native_root = (native_root or Path(__file__).resolve().parents[1] / 'native').resolve()
    contents = {}
    runtime_includes = ('runtime/include/', 'engine/include/')
    project_includes = ('native/', *('upstream/runtime/' + name for name in runtime_includes))

    def read_header(kind, name):
        key = (kind, name)
        if key not in contents:
            if kind == 'runtime':
                root, relative = runtime, name
            elif name.startswith('native/'):
                root, relative = native_root, name.removeprefix('native/')
            else:
                # Quoted includes resolve beside the actual native source, even
                # when the caller supplied a separate runtime checkout.
                root, relative = native_root.parent / 'upstream/runtime', name.removeprefix('upstream/runtime/')
            path = root / relative
            if path.is_symlink() or not path.resolve().is_relative_to(root.resolve()):
                raise ValueError('header escapes its directory: ' + name)
            contents[key] = path.read_bytes() if path.is_file() else None
        return contents[key]

    pending = [('generated', name) for name in files]
    visited, headers = set(), {}
    while pending:
        kind, name = pending.pop()
        if (kind, name) in visited:
            continue
        visited.add((kind, name))
        data = (files[name].read_bytes() if kind == 'generated' else
                read_header(kind, name))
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
                          ('runtime', 'engine/include/' + quoted), ('project', 'native/' + quoted)]
            for location, candidate in candidates:
                candidate = posixpath.normpath(candidate)
                if location == 'generated':
                    exists = candidate in files
                else:
                    prefixes = project_includes if location == 'project' else runtime_includes
                    exists = candidate.startswith(prefixes) and read_header(location, candidate) is not None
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
                    # Preserve the profile digest while normalizing its workspace path.
                    item = '-fprofile-use=$PGO_INPUT/' + posixpath.basename(profile)
            flags.append(item)
            index += 1
        if name in units:
            raise ValueError('duplicate generated compile command: ' + name)
        units[name] = flags
    return {'target': target, 'units': dict(sorted(units.items())), 'basis': 'cmake-compile-commands'}


# Stable composition order for the supported native PC executable. The last
# publication owns generated/, so no partially instrumented executable is produced.
FMV_PRODUCER_HEADERS = ('runtime/include/at1_fmv_hooks.hpp', 'runtime/include/at1_fmv_frame.hpp')
NATIVE_TRANSFORMS = (
    ('text', 'at1-text-instrumentation.json'),
    ('fastboot', 'at1-fastboot-instrumentation.json'),
    ('widescreen', 'at1-widescreen-instrumentation.json'),
    ('fmv', 'at1-fmv-instrumentation.json'),
    ('movie_file', 'at1-movie-file-instrumentation.json'),
    ('controller', 'at1-controller-instrumentation.json'),
    ('card', 'at1-card-instrumentation.json'),
    ('dialogue_pointer', 'at1-dialogue-pointer-instrumentation.json'),
    ('pointer', 'at1-pointer-instrumentation.json'),
    ('recipe_pointer', 'at1-recipe-pointer-instrumentation.json'),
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


def compile_native_sources(raw, elf, runtime, *, through=None, project=None, cache=None):
    """Compile an admitted raw inventory; transforms cannot publish intermediate products."""
    project = Path(project) if project is not None else Path(__file__).resolve().parents[1]
    with native_tool_imports(project / 'tools'):
        from aot_stage import (Compilation, NATIVE_STAGES, RAW_RECEIPT, file_hashes,
                               load_binding, plain_path, read_inputs, require_retail_elf,
                               source_inventory, validate_compilation_record)
        raw = plain_path(raw).resolve()
        original = read_inputs(raw)
        provenance = load_binding(raw / RAW_RECEIPT)
        raw_proof = original.pop(RAW_RECEIPT)
        require_retail_elf(plain_path(elf).read_bytes())
        if (provenance.get('format') != 'at1-raw-ee-translation-v1' or
                provenance.get('files') != file_hashes(original) or
                provenance.get('inputs', {}).get('elf') != digest(elf)):
            raise ValueError('raw translation producer/inventory binding drift')
        if through is not None and through not in NATIVE_STAGES:
            raise ValueError('unknown native compilation stage: ' + through)
        compilation = Compilation(original, provenance, source_inventory(project))
        with compilation.editing():
            for mode in NATIVE_STAGES:
                producer = load_native_producer(project / 'tools' / ('instrument_' + mode + '_units.py'))
                options = {'desktop_modal': True} if mode in ('pointer', 'recipe_pointer') else {}
                if mode in ('controller', 'card', 'movie_file', 'resource'):
                    options['runtime'] = runtime
                def produce():
                    return producer.compose(compilation.files, elf, **options)
                compilation.files, compilation.stages[mode] = (produce() if cache is None else
                    cache.run(mode, compilation.files, producer, produce))
                if mode == through:
                    break
        if {**original, RAW_RECEIPT: raw_proof} != read_inputs(raw):
            raise ValueError('generated input changed during translation')
        if source_inventory(project) != compilation.sources:
            raise ValueError('native compilation source changed during translation')
        validate_compilation_record(compilation.record, complete=through is None)
        if cache is not None:
            cache.verify()
        return compilation


def generate_native_sources(raw, generated, elf, runtime, cache=None, *, stages=None, project=None):
    """Internal migration adapter; the only filesystem product is the compilation."""
    through = None if stages is None else tuple(stages)[-1][0]
    compilation = compile_native_sources(raw, elf, runtime, through=through, project=project, cache=cache)
    compilation.write(generated)
    from aot_stage import COMPILATION_RECEIPT
    for mode, record in compilation.stages.items():
        yield mode, COMPILATION_RECEIPT, generated, None, record


def read_native_compilation(generated, native, project=None):
    from aot_stage import (COMPILATION_RECEIPT, file_hashes, load_binding, read_inputs,
                           source_inventory, validate_compilation_record)
    project = Path(project) if project is not None else Path(__file__).resolve().parents[1]
    path = generated / COMPILATION_RECEIPT
    selected = native.get('native_compilation', {})
    if (path.is_symlink() or not path.is_file() or
            {key: value for key, value in selected.items() if key != 'path'} != file_binding(path)):
        raise ValueError('native compilation selected receipt drift')
    record = validate_compilation_record(load_binding(path), elf_sha=native.get('elf_sha256'),
                                         source_hashes=source_inventory(project))
    files = read_inputs(generated)
    files.pop(COMPILATION_RECEIPT)
    if file_hashes(files) != record['output']:
        raise ValueError('native compilation final generated inventory drift')
    return record


def publish_player_directory(stage: Path, destination: Path) -> None:
    # Even an empty destination claimed after preflight belongs to its creator.
    # This driver runs under Linux/WSL; use the same no-replace operation as the
    # asset publisher instead of POSIX rename, which can replace an empty dir.
    fs = load_tool(Path(__file__).with_name('asset_filesystem.py'))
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
        canonical_sources = validate_native_sources(runtime)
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
    vulkan = load_tool(Path(__file__).with_name('build_vulkan.py'))
    vulkan_cache = vulkan.shared_cache_dir(sdk / 'at1-vulkan-target')
    vulkan_library = vulkan.build(project=project, target=vulkan.WINDOWS_TARGET,
                             target_dir=vulkan_cache, linker=compiler, jobs=args.jobs)
    receipt['graphics'] = {'implementation': 'at1-vulkan',
                           'library': {'path': str(vulkan_library), **file_binding(vulkan_library)},
                           'cargo_lock_sha256': digest(project / 'upstream/runtime/engine/vulkan/Cargo.lock'),
                           'sources': vulkan.source_binding(project)}
    font_tools = font_profile_tools()
    entrypoint_files = (*EMBEDDED_ENTRY_SOURCES, font_tools.READER, font_tools.TOOL)
    receipt['entrypoint'] = EMBEDDED_PLAYER_ENTRY
    receipt['entrypoint_source_files'] = {name: digest(project / name) for name in entrypoint_files}
    receipt['font_assets'] = font_tools.admit(project)
    receipt['entrypoint_game_data'] = {'magic': 'AT1LAY01', 'requires': ['boot.elf', 'disc.at1layout']}
    if 'host/at1_cursor.hpp' in source['source_files']:
        if 'cmake/embed-cursors.cmake' not in source['source_files']:
            raise ValueError('native cursor source requires the embedded cursor producer')
        receipt['cursor_assets'] = {name: file_binding(Path(__file__).resolve().parents[1] / name)
                                    for name in CURSOR_FILES}
    receipt['native_hd'] = {'environment': 'PS2_NATIVE_TEXTURES', 'backend': 'native-vulkan',
                            'source_files': {name: canonical_sources[name] for name in HD_NATIVE_SOURCES}}
    translator = args.translator.resolve(strict=True)
    receipt['translator'] = {'path': str(translator), **file_binding(translator)}
    driver = Path(__file__).resolve()
    receipt['build_driver'] = {'path': str(driver), **file_binding(driver)}
    # One production profile: the ordered native producer chain is part of
    # every executable. Source instrumentation is separate from user choices
    # such as language, opening skip and display aspect ratio.
    receipt['build_profile'] = 'at1-native-pc-v1'
    receipt['resource_manifest'] = resource_manifest_binding()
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
        environment = os.environ.copy()
        environment['TEMP'] = environment['TMP'] = winpath(Path(environment['AGENT_RUN_DIR']))
        inherited = [item for item in environment.get('WSLENV', '').split(':')
                     if item and item.split('/')[0] not in {'TEMP', 'TMP'}]
        environment['WSLENV'] = ':'.join([*inherited, 'TEMP', 'TMP'])
        lock_started = time.monotonic()
        fcntl.flock(native_lock, fcntl.LOCK_EX)
        receipt['timings']['sdk_lock_wait_seconds'] = round(time.monotonic() - lock_started, 3)
        if destination.exists() or (generated.exists() and any(generated.iterdir())):
            raise FileExistsError('refusing to overwrite a prior revision after acquiring the SDK lock')
        target = subprocess.check_output([str(compiler), '-dumpmachine'], text=True).strip()
        receipt['compiler_target'] = target
        if target != WINDOWS_TARGET:
            raise ValueError('unexpected compiler target: ' + target)
        persistent = not args.no_build_cache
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
        compilation = compile_native_sources(raw, elf, runtime, cache=stage_cache)
        compilation.write(generated)
        from aot_stage import COMPILATION_RECEIPT
        compilation_path = generated / COMPILATION_RECEIPT
        receipt['native_compilation'] = {'path': str(compilation_path), **file_binding(compilation_path)}
        if stage_cache is not None:
            receipt['native_stage_cache_hits'] = stage_cache.hits
        receipt['game_inputs'] = game_inputs(generated, runtime)
        receipt['ui_source_profile'] = validate_ui_profile_receipt(generated, receipt)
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
            receipt['build_workspace'] = {'mode': 'disabled'}
        profile_snapshot = optimization.stage_profile(build.parent / 'pgo-inputs')
        profile_windows = winpath(profile_snapshot) if profile_snapshot else None
        if optimization.generate is not None:
            optimization.generate.mkdir(parents=True, exist_ok=True)
        planning_started = time.monotonic()
        # Keep Ninja-generated object/depfile paths short on the UNC-backed
        # native Windows build route, including temporary output names.
        configure = [winpath(cmake), '-S', winpath(compile_runtime), '-B', '.', '-G', 'Ninja',
                     '-DCMAKE_BUILD_TYPE=Release', '-DCMAKE_OBJECT_PATH_MAX=160',
                     '-DCMAKE_EXPORT_COMPILE_COMMANDS=ON',
                     '-DCMAKE_CXX_COMPILER=' + winpath(compiler), '-DCMAKE_MAKE_PROGRAM=' + winpath(ninja),
                     '-DCMAKE_CXX_FLAGS=-ffp-contract=off', '-DPS2_GENERATED=' + winpath(compile_generated),
                     '-DAT1_VULKAN_LIBRARY=' + winpath(vulkan_library),
                     '-DSDL2_DIR=' + winpath(deps / 'sdl2/lib/cmake/SDL2')]
        configure.append('-DAT1_NATIVE_SOURCE_DIR=' + winpath(compile_project / 'native'))
        configure.append('-DAT1_PLAYER_ASSETS=' + winpath(project / 'assets'))
        configure.extend(optimization.cmake_options(profile_snapshot, winpath))
        if optimization.lto == 'thin':
            configure.extend(('-DCMAKE_AR=' + winpath(ar), '-DCMAKE_RANLIB=' + winpath(ranlib)))
        compile_command = [winpath(cmake), '--build', '.', '--parallel', str(args.jobs), '--target', 'ps2run']
        receipt['mapped_configure'] = configure
        plan = Path(os.environ['AGENT_OBJ_DIR']) / 'plan'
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

        receipt['timings']['planning_seconds'] = round(time.monotonic() - planning_started, 3)
        compile_started = time.monotonic()
        build_commands = []
        if persistent and not re.match(r'^[A-Za-z]:/', winpath(build)):
            # UNC pushd may assign a different drive on the next invocation.
            # A native Windows volume has a stable drive: retain the CMake
            # cache there, including its compiler detection and probe results.
            build_commands.append([winpath(cmake), '-E', 'rm', '-f', 'CMakeCache.txt'])
        build_commands.append(configure)
        build_commands.append([winpath(cmake), '-E', 'copy', *plan_files, winpath(plan)])
        windows_run(*build_commands, compile_command)
        receipt['timings']['configure_build_seconds'] = round(time.monotonic() - compile_started, 3)
        validation_started = time.monotonic()
        compile_binding = bind_compile_plan()
        if game_compile_commands(build, *compile_inputs) != compile_binding:
            raise RuntimeError('generated game compile contract changed during native compilation')
        if digest(elf) != source_hash:
            raise RuntimeError('ELF changed during native compilation')
        if digest(compiler) != receipt['compiler_sha256']:
            raise RuntimeError('compiler changed during native compilation')
        optimization.verify(profile_snapshot)
        if file_binding(translator) != {k: v for k, v in receipt['translator'].items() if k != 'path'}:
            raise RuntimeError('translator changed during native compilation')
        validate_transform_inputs(receipt)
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
        read_native_compilation(generated, receipt)
        if source_identity(runtime, args.source_binding) != source:
            raise RuntimeError('runtime source changed during native compilation')
        for name, expected in receipt.get('cursor_assets', {}).items():
            if file_binding(Path(__file__).resolve().parents[1] / name) != expected:
                raise RuntimeError('cursor source changed during native compilation: ' + name)
        if validate_native_sources(runtime) != canonical_sources:
            raise RuntimeError('canonical native sources changed during native compilation')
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
        font_tools.install(project, payload, receipt['font_assets'])
        payload_names = ([p.name for p in payload.iterdir() if p.is_file()]
                         + list(receipt.get('font_assets', {})))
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
