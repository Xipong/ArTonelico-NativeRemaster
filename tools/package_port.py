#!/usr/bin/env python3
"""Export a receipt-bound player or source ZIP; never build or launch a game.

Original discs are never read or copied. Imported native game data is included
only with the explicit PLAYER --game-data directory and its producer validation.

Python 3.10+ stdlib and Git only. Set AGENT_RUN_DIR and AGENT_OUT_DIR to fresh
work directories. Private inputs are explicit CLI arguments, never inferred
from sibling projects.
"""
from __future__ import annotations

import argparse
import ast
import configparser
from contextlib import contextmanager, nullcontext
import errno
from functools import cache
import hashlib
import importlib.util
import json
import os
from pathlib import Path, PurePosixPath
import re
import shutil
import stat
import struct
import subprocess
import sys
import tempfile
from typing import NoReturn
import zipfile

PROJECT = Path(__file__).resolve().parents[1]


@cache
def build_helper():
    spec = importlib.util.spec_from_file_location('_at1_export_builder', Path(__file__).with_name('build_windows.py'))
    helper = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(helper)
    return helper


_NATIVE_SOURCES = build_helper()._NATIVE_SOURCES

RUNTIME_FILES = ('ArTonelico.exe', 'SDL2.dll', 'libc++.dll', 'libunwind.dll', 'libwinpthread-1.dll')
EMBEDDED_PLAYER_ENTRY = build_helper().EMBEDDED_PLAYER_ENTRY
EMBEDDED_ENTRY_SOURCES = frozenset(build_helper().EMBEDDED_ENTRY_SOURCES)
ASSET_INPUT = 'core/runtime/src/render/at1_asset_input.hpp'
CURSOR_FILES = build_helper().CURSOR_FILES
COMPONENT_LAYOUT = 'disc.at1layout'
COMPONENT_FORMAT = 'at1-native-component-data-v1'
COMPONENT_BUILDER = 'tools/build_component_data.py'
STREAM_TOOL = 'tools/install_stream_audio.py'
STREAM_NATIVE = 'at1_installed_stream.hpp'
STREAM_READER = 'native/' + STREAM_NATIVE
RPK_TOOL = 'tools/install_rpk_assets.py'
RPK_NATIVE = 'at1_installed_rpk.hpp'
RPK_READER = 'native/' + RPK_NATIVE
PROGRAM_TOOL = 'tools/program_image.py'
PROGRAM_READER = 'native/at1_program_image.hpp'
PROGRAM_SUFFIXES = {Path(path).suffix for path in build_helper().load_tool(PROJECT / PROGRAM_TOOL).PATHS}
COMPONENT_READERS = (STREAM_READER, RPK_READER, PROGRAM_READER, _NATIVE_SOURCES.PROGRAM_BANK_READER)
# Offline importer closure, not a list of runtime data formats.
COMPONENT_IMPORTS = ('tools/asset_filesystem.py', 'tools/at1_iso_root.py', 'tools/native_sources.py',
                     PROGRAM_TOOL, STREAM_TOOL, RPK_TOOL)
COMPONENT_TOOLS = (COMPONENT_BUILDER, *COMPONENT_IMPORTS, _NATIVE_SOURCES.PROGRAM_BANK_TOOL, _NATIVE_SOURCES.MEDIA_TOOL)
COMPONENT_MAX_LOGICAL = 16 << 30
COMPONENT_BOOT_FILES = build_helper().EMBEDDED_GAME_DATA['requires']
RETIRED_DISC_SUFFIXES = {'.iso', '.at1pak', '.pak'}

JAPANESE_PACK = ('Japanese.at1pack', 'localization/ja/crystal-help.lang')
READER_FILES = ('docs/player/README.md', 'docs/player/steam-deck.md', 'docs/build/portable-package.md', 'config/launcher-defaults.ini',
                'docs/player/native-resource-selection.md', 'config/resource-pack.example.at1pack')
TEXTURE_LABEL_PRODUCER = 'tools/build_native_labels.py'
TEXTURE_LABEL_PACKAGE = 'localization/ru-opening/menu.at1labels'
TEXTURE_LABEL_FONT_LICENSE = 'localization/ru-opening/typeface/OFL.txt'
TEXTURE_LABEL_PLAYER_LICENSE = 'licenses/Days-One-OFL.txt'
CAPTION_RASTERIZER_HEADER = 'native/stb_truetype.h'
CAPTION_RASTERIZER_NOTICE = 'licenses/stb_truetype-LICENSE.txt'
CAPTION_RASTERIZER_NOTICE_SHA256 = '9407f57d550d1d36974de15c7aad3dbf21e59c4b3312fc762157f05fdea6ff41'
# AT1LBL3 carries the original TTF and editable caption records.
NATIVE_LABEL_MAGIC = b'AT1LBL3\0'
NATIVE_LABEL_BOUNDS = (84, 512 << 10)
NATIVE_LABEL_PROVENANCE = 'at1-native-label-package-v3'
COMPONENT_CONSUMERS = ('CMakeLists.txt', 'host/game_data_boot.hpp', 'runtime/src/disc.cpp', 'runtime/include/ps2/disc.hpp')
SLICE_TOOLS = ('tools/native_graphics_plan.py', 'tools/native_scene_plan.py', 'tools/instrument_resource_units.py', 'tools/native_resource_plan.py', 'tools/native_field_plan.py', 'tools/native_audio_plan.py', 'tools/native_service_plan.py', 'tools/instrument_glyph_cache_units.py', 'tools/build_native_resources.py',
               'tools/build_windows.py', 'tools/verify_ru_source_build.py', 'tools/native_plan.py',
               'tools/artonelico_resources.py',
               'tools/resource_profile.py', 'tools/asset_registry.py', 'tools/game_source_bindings.py',
               'config/native-resource-profile.json', 'tools/at1_tim2.py', 'tools/at1_lzr.py',
               'tools/native_input_plan.py', 'tools/native_battle_plan.py',
               'tools/at1_iso_root.py', RPK_TOOL, PROGRAM_TOOL)
def edited_resource_tools(receipt):
    return ('tools/edit_native_resources.py', 'tools/asset_filesystem.py') if isinstance(receipt, dict) and receipt.get('format') == 'at1-native-resources-edited-v1' else ()


def slice_tool_inventory(profile, package, selected):
    """Bind every tool the resource producer uses to the verified archive."""
    resource_inputs = (*profile.BUILD_INPUTS, *profile.DISC_INPUTS, *profile.RESOURCE_PROJECT_ADAPTERS)
    return {*SLICE_TOOLS, *edited_resource_tools(package), *selected,
            *(name for name in resource_inputs if not name.startswith(('native/', 'upstream/runtime/')))}


def resource_producer_tool(receipt):
    return 'tools/edit_native_resources.py' if edited_resource_tools(receipt) else 'tools/build_native_resources.py'


ADX_SOURCES = _NATIVE_SOURCES.ADX_SOURCES
@cache
def compilation_tools():
    return build_helper().load_tool(Path(__file__).with_name('aot_stage.py'))


COMPILATION_RECEIPT = compilation_tools().COMPILATION_RECEIPT

@cache
def native_compiler_tools():
    plan = build_helper().load_tool(Path(__file__).with_name('native_plan.py'))
    return ('tools/native_compilation.py', *plan.PLAN_SOURCES,
            *('tools/instrument_' + mode + '_units.py' for mode in compilation_tools().NATIVE_STAGES
              if mode not in plan.GENERATED_STAGES))


@cache
def native_transform(mode):
    return build_helper().load_tool(Path(__file__).with_name('instrument_' + mode + '_units.py'))


@cache
def resource_hook_pcs() -> frozenset[str]:
    return frozenset(native_transform('resource').RESOURCE_HOOKS)


@cache
def audio_hook_pcs() -> frozenset[str]:
    """Resolve the admitted audio owners and resumable ADX decoders."""
    producer = build_helper().load_tool(Path(__file__).with_name('native_audio_plan.py'))
    return producer.hook_pcs()


RESOURCE_SELECTION = 'config/native-resource-package.json'
NATIVE_FONT_BLOB = 'game-data/fonts.at1res'
RESOURCE_ELF_SHA = '2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15'
TEXTURE_LOCALE_MANIFEST = 'localization/ru-opening/texture-localization.json'
TEXTURE_LOCALE_BANK = 'localization/ru-opening/textures/locale.at1dds'
HD_NATIVE_SOURCES = _NATIVE_SOURCES.HD_NATIVE_SOURCES
# Match the runtime readers' bounds. Package semantics/source bytes are checked
# by the compiler/runtime, not reinterpreted or blessed by this ZIP writer.
RU_PACKAGES = (
    ('ru_opening_package', 'localization/ru-opening/opening.at1ru', b'AT1RU04\0', 64 << 20),
    ('ru_ui_package', 'localization/ru-opening/basic-ui.at1ui', b'AT1UI01\0', 32 << 20),
)
RU_OPENING_EDITS = 'localization/ru-opening/opening.at1text'
RU_OPENING_EDITS_LIMIT = 4 << 20
RU_OPENING_EDITS_DOC = 'localization/EDITABLE_DIALOGUE.md'
PC_SETTINGS_TEXT_SAMPLE = 'localization/pc-settings.lang'
CAMPAIGN_TARGETS = ('localization/ru-campaign/story.targets.json', 'localization/ru-campaign/ui.targets.json')
CAMPAIGN_COMPILER = 'tools/compile_campaign_targets.py'
CAMPAIGN_SOURCE_FILES = (*CAMPAIGN_TARGETS, 'localization/ru-campaign/README.md', CAMPAIGN_COMPILER,
                         'tools/compile_native_text_overlay.py', 'tools/compile_native_ui_text.py')
PC_SETTINGS_TEXT_GUIDE = 'docs/ui/settings/native-pc-settings-model.md'
SETTINGS_DOCS = (PC_SETTINGS_TEXT_SAMPLE, PC_SETTINGS_TEXT_GUIDE, 'localization/README.md')
RU_BATTLE_TEXT = 'localization/ru-opening/battle.at1text'
RU_BATTLE_TEXT_HEADER = 'native/at1_battle_text.hpp'
RU_BATTLE_TEXT_DOC = 'docs/localization/native-battle-captions.md'
RU_BATTLE_TEXT_LIMIT = 16 << 10
RU_BATTLE_TEXT_IDS = {
    *('battle.command.' + name for name in ('attack', 'skill', 'defend', 'item', 'sing', 'change_song',
        'execute_song', 'retreat', 'cancel', 'wait')),
    *('battle.name.' + name for name in ('lyner', 'orica', 'misha', 'jack', 'krusche', 'radolf', 'ayatane', 'shurelia')),
    'heading.reyvateil', 'heading.commands', 'stat.hp', 'stat.mp',
}
RU_BATTLE_FORMAT_FIELDS = {
    'format.stats': {'current', 'max'},
    'format.burst': {'value'},
}
NAMED_TEXT_PART = re.compile(r'\{\{|\}\}|\{([a-z]+)\}|[^{}]+')
SOURCE_SUFFIXES = {'.py', '.cpp', '.hpp', '.h', '.cc', '.c', '.cxx', '.hxx', '.inc', '.inl', '.md', '.txt',
                   '.json', '.toml', '.lock', '.rs', '.ini', '.patch', '.ps1', '.sh', '.cmake', '.glsl', '.vert', '.frag', '.comp', '.ttf', '.svg', '.rgba', '.html'}
SOURCE_AGENT_DOCS = ('.github/AGENTS.md', 'game-data/AGENTS.md')
FORBIDDEN_SUFFIXES = {*RETIRED_DISC_SUFFIXES, *PROGRAM_SUFFIXES, '.elf', '.rpk', '.evd', '.a', '.o', '.obj', '.exe', '.dll', '.pdb', '.map',
                      '.pyc', '.csv', '.tsv', '.xlsx', '.at1ovl', '.at1ru', '.at1text', '.at1ui', '.at1labels', '.at1layout', '.at1res', '.dds', '.zip', '.bin', '.idx', '.ps2'}
SHA = re.compile(r'[0-9a-f]{64}\Z')


def fail(message) -> NoReturn:
    raise ValueError(message)


WINDOWS_DEVICE_NAMES = frozenset({
    'CON', 'PRN', 'AUX', 'NUL',
    *(f'COM{i}' for i in range(1, 10)),
    *(f'LPT{i}' for i in range(1, 10)),
})


def safe_name(name: str) -> str:
    """One canonical Windows-safe POSIX member; no ADS, traversal or alias names."""
    if not isinstance(name, str) or not name or '\\' in name or ':' in name or '\x00' in name:
        fail('unsafe relative path: ' + repr(name))
    p = PurePosixPath(name)
    if p.is_absolute() or p.as_posix() != name or any(x in {'', '.', '..'} for x in p.parts):
        fail('unsafe relative path: ' + repr(name))
    for part in p.parts:
        if (part.endswith((' ', '.')) or any(ord(c) < 32 or c in '<>"|?*' for c in part)
                or part.split('.')[0].upper() in WINDOWS_DEVICE_NAMES):
            fail('unsafe Windows relative path: ' + name)
    return name


def contained(root: Path, name: str) -> Path:
    safe_name(name)
    path = root / name
    for part in [path, *path.parents]:
        if part == root.parent:
            break
        if part.is_symlink():
            fail('symlink input refused: ' + str(part))
    if not path.is_file() or not path.resolve().is_relative_to(root.resolve()):
        fail('missing regular input: ' + str(path))
    return path


digest = build_helper().digest
binding = build_helper().file_binding


def check_binding(path: Path, expected: dict, label: str):
    if (not isinstance(expected, dict) or set(expected) != {'size', 'sha256'}
            or not isinstance(expected['size'], int) or expected['size'] < 0
            or not isinstance(expected['sha256'], str) or not SHA.fullmatch(expected['sha256'])
            or binding(path) != expected):
        fail(label + ' content/receipt drift')


def decode_json(data, label):
    def pairs(items):
        result = {}
        for k, v in items:
            if k in result:
                fail('duplicate JSON key: ' + k)
            result[k] = v
        return result
    value = json.loads(data, object_pairs_hook=pairs)
    if not isinstance(value, dict):
        fail('JSON object required: ' + str(label))
    return value


def load_json(path: Path):
    return decode_json(path.read_text(encoding='utf-8'), path)


def verified_source_files(identity: dict) -> dict:
    """Committed native files and reviewed patches have equal provenance."""
    if not isinstance(identity, dict) or identity.get('binding_format') != 'at1-source-tree-v1' or 'source_files' not in identity:
        fail('complete current source-tree inventory required')
    files = identity['source_files']
    if (set(identity) != {'revision', 'root_prefix', 'modified_files', 'source_files',
                          'diff_sha256', 'binding_format', 'manifest_sha256'}
            or identity.get('binding_format') != 'at1-source-tree-v1' or not isinstance(files, dict)
            or not isinstance(identity.get('modified_files'), dict)
            or not isinstance(identity.get('revision'), str)
            or not re.fullmatch(r'[0-9a-f]{40}(?:[0-9a-f]{24})?', identity['revision'])
            or not isinstance(identity.get('root_prefix'), str)
            or any(not isinstance(identity.get(key), str) or not SHA.fullmatch(identity[key])
                   for key in ('diff_sha256', 'manifest_sha256'))
            or not files or any(not isinstance(h, str) or not SHA.fullmatch(h) for h in files.values())):
        fail('invalid complete source-tree inventory')
    if identity['root_prefix']:
        safe_name(identity['root_prefix'])
    for name in files:
        safe_name(name)
    if not set(identity.get('modified_files', {})) <= set(files) or any(
            files.get(name) != value for name, value in identity.get('modified_files', {}).items()):
        fail('complete source-tree/modified-file disagreement')
    snapshot = {'format': identity['binding_format'], 'base_revision': identity['revision'],
                'root_prefix': identity['root_prefix'], 'files': files,
                'diff_sha256': identity['diff_sha256']}
    encoded = json.dumps(snapshot, sort_keys=True, ensure_ascii=False, separators=(',', ':')).encode('utf-8')
    if hashlib.sha256(encoded).hexdigest() != identity['manifest_sha256']:
        fail('complete source-tree identity manifest mismatch')
    return files


class Payload:
    def __init__(self, archive=None):
        self.archive = archive
        self.files = {}
        self.inventory = {}
        self.folded = set()

    def add(self, name: str, value: Path | bytes | memoryview | TextureBank, *, verified_binding: dict | None = None):
        safe_name(name)
        if name.casefold() in self.folded:
            fail('duplicate/case-colliding payload member: ' + name)
        if verified_binding is not None:
            if not isinstance(value, Path) or not valid_positive_binding(verified_binding):
                fail('invalid verified payload record: ' + name)
            if value.stat().st_size != verified_binding['size']:
                fail('payload changed after producer validation: ' + name)
            inventory = dict(verified_binding)
        elif isinstance(value, TextureBank):
            # Generate the verified member straight into the unpublished archive.
            # A check or final receipt pass needs the same bytes only for hashing.
            writer = self.archive.open(package_member_info(name), 'w', force_zip64=True) if self.archive else nullcontext(None)
            with writer as output:
                inventory = value.write(output)
        elif isinstance(value, Path):
            inventory = binding(value)
        else:
            inventory = {'size': len(value), 'sha256': hashlib.sha256(value).hexdigest()}
        self.folded.add(name.casefold())
        self.files[name] = value
        self.inventory[name] = inventory

    def file(self, root: Path, name: str, target: str | None = None):
        self.add(target or name, contained(root, name))

    def tree(self, root: Path, prefix: str):
        if root.is_symlink() or not root.is_dir():
            fail('missing real directory: ' + str(root))
        for p in sorted(root.rglob('*')):
            if p.is_symlink():
                fail('symlink input refused: ' + str(p))
            if p.is_file():
                self.file(root, p.relative_to(root).as_posix(), prefix + '/' + p.relative_to(root).as_posix())


def validate_fonts(project: Path, payload: Payload):
    selected = build_helper().font_profile_tools().admit(project)
    for name, expected in selected.items():
        payload.file(project, name)
        if payload.inventory[name] != expected:
            fail('font payload changed while planning export: ' + name)
    return selected


def validate_defaults(project: Path):
    cfg = configparser.ConfigParser(interpolation=None, strict=True)
    cfg.read(contained(project, 'config/launcher-defaults.ini'), encoding='utf-8-sig')
    if (cfg.sections() != ['launcher'] or cfg.defaults() or 'iso' in cfg['launcher']
            or cfg['launcher'].get('textures', '') or cfg['launcher'].get('user_data') != 'user-data'
            or cfg['launcher'].get('profile') not in ('auto', 'desktop-fhd')):
        fail('launcher defaults must be portable: no ISO key, empty textures, user-data, auto or desktop-fhd')
    if (cfg['launcher'].get('language', 'japanese') != 'japanese'
            or cfg['launcher'].get('text_package', '') or cfg['launcher'].get('ui_text_package', '')):
        fail('launcher defaults must keep japanese language and empty text/UI packages')
    if any(cfg['launcher'].get(key, '') for key in ('text_edits', 'battle_text')):
        fail('launcher defaults must keep text_edits and battle_text empty')
    if any(key in cfg['launcher'] for key in ('renderer', 'scale')):
        fail('retired renderer/GS scale defaults; use render_percent')
    if 'game_data' in cfg['launcher']:
        fail('launcher defaults must use game-data autodetection; use launcher --game-data DIR for an override')
    # Includes future optional translation paths: no source/workspace absolute defaults.
    for key, value in cfg['launcher'].items():
        if value and (value.startswith(('/', '\\')) or ':' in value or '..' in PurePosixPath(value).parts):
            fail('nonportable launcher default: ' + key)


def player_defaults(project: Path, textures: str | None) -> bytes:
    """Customize only archive bytes; the supplied texture path is never opened."""
    text = contained(project, 'config/launcher-defaults.ini').read_text(encoding='utf-8-sig')
    if textures is not None:
        if (not textures or textures != textures.strip()
                or any(ord(c) < 32 or c in '\x7f\x85\u2028\u2029' for c in textures)
                or textures.startswith('\ufeff')):
            fail('unsafe --textures: nonempty INI path without controls/newlines/outer whitespace required')
        text, count = re.subn(r'^\s*textures\s*=[^\r\n]*$', lambda _: 'textures=' + textures,
                             text, flags=re.M)
        if count != 1:
            fail('canonical INI must have one explicit textures entry')
    return text.encode('utf-8')


def add_runtime_payload(payload: Payload, root: Path, receipt: dict, runtime_files, staged_fonts):
    values = receipt.get('payload')
    if receipt.get('status') != 'built' or not isinstance(values, dict):
        fail('build receipt must have status=built and payload inventory')
    # Validate ALL paths, even debug artifacts which will not be exported.
    for name in values:
        safe_name(name)
    if set(values) != set(runtime_files).union(staged_fonts):
        fail('required payload inventory mismatch: ' + str(root))
    # Fonts ship from their canonical project sources. Check their staged build
    # copies independently. Runtime binaries ship from the build itself.
    for name in staged_fonts:
        check_binding(contained(root, name), values[name], name)
    for name in runtime_files:
        path = contained(root, name)
        check_binding(path, values[name], name)
        payload.add(name, path, verified_binding=values[name])


def validate_ru_options(args) -> bool:
    present = [getattr(args, key) is not None for key, *_ in RU_PACKAGES]
    if any(present) and not args.player:
        fail('--ru-opening-package/--ru-ui-package are PLAYER-only, never SOURCE inputs')
    if any(present) and not all(present):
        fail('--ru-opening-package and --ru-ui-package must be supplied together')
    if getattr(args, 'native_labels_package', None) is not None and not (args.player and all(present)):
        fail('--native-labels-package is PLAYER-only and requires both RU packages')
    if getattr(args, 'ru_opening_edits', None) is not None and not (args.player and all(present)):
        fail('--ru-opening-edits is PLAYER-only and requires both RU packages')
    if getattr(args, 'ru_battle_text', None) is not None and (not args.player or not all(present)
            or getattr(args, 'native_labels_package', None) is None):
        fail('--ru-battle-text is native PLAYER-only and requires both RU packages and --native-labels-package')
    return all(present)


def validate_ru_battle_format(text, fields, line):
    def error():
        fail(f'RU battle text line {line}: expected a bounded template with each required field once')

    if (len(text) > 96 or len(text.encode('utf-8')) > 256
            or any(c < ' ' or '\x7f' <= c <= '\x9f' or c in '\u2028\u2029' for c in text)):
        error()
    end = 0
    used = set()
    for part in NAMED_TEXT_PART.finditer(text):
        field = part.group(1)
        if part.start() != end or (field is not None and (field not in fields or field in used)):
            error()
        if field is not None:
            used.add(field)
        end = part.end()
    if end != len(text) or used != fields:
        error()


def validate_ru_battle_text(content):
    if not 1 <= len(content) <= RU_BATTLE_TEXT_LIMIT:
        fail('RU battle text size bound')
    rows = [row.removesuffix('\r') for row in content.decode('utf-8-sig').split('\n')]
    if rows[0] != 'AT1BATTLE1' or any('\x00' in row for row in rows):
        fail('RU battle text requires AT1BATTLE1 UTF-8 text')
    found = set()
    for line, row in enumerate(rows[1:], 2):
        if not row or row.startswith('#'):
            continue
        label, separator, text = row.partition('\t')
        fields = RU_BATTLE_FORMAT_FIELDS.get(label)
        if not separator or (fields is None and label not in RU_BATTLE_TEXT_IDS) or label in found:
            fail(f'RU battle text line {line}: invalid or repeated label ID')
        if fields is not None:
            validate_ru_battle_format(text, fields, line)
        elif (not 1 <= len(text) <= 40 or not text.strip(' ')
              or any(not (' ' <= c <= '~' or 'А' <= c <= 'я' or c in 'Ёё') for c in text)):
            fail(f'RU battle text line {line}: caption must be 1–40 printable ASCII/Russian characters')
        found.add(label)


def validate_ru_opening_edits(content, baseline_sha):
    if len(content) > RU_OPENING_EDITS_LIMIT:
        fail('RU opening edits size bound')
    text = content.decode('utf-8-sig')
    if '\x00' in text:
        fail('RU opening edits must be UTF-8 text without NUL')
    header = text.split('\n', 1)[0].removesuffix('\r')
    if header != 'AT1TEXT1\t' + baseline_sha:
        fail('RU opening edits baseline package SHA mismatch')


def ru_package(path: Path, magic: bytes, limit: int) -> Path:
    path = path.absolute()
    if any(p.is_symlink() for p in (path, *path.parents)):
        fail('symlink RU package input refused: ' + str(path))
    size = path.stat()
    if not stat.S_ISREG(size.st_mode):
        fail('regular RU package input required: ' + str(path))
    if not len(magic) <= size.st_size <= limit:
        fail('RU package size bound: ' + str(path))
    with path.open('rb') as stream:
        if stream.read(len(magic)) != magic:
            fail('RU package magic mismatch: ' + str(path))
    return path


def check_native_labels_prefix(magic: bytes, size: int):
    if magic != NATIVE_LABEL_MAGIC:
        fail('native labels package magic mismatch')
    minimum, maximum = NATIVE_LABEL_BOUNDS
    if not minimum <= size <= maximum:
        fail('native labels package size bound')


def native_labels_package(path: Path) -> Path:
    # Opaque compiler output, not a second recipe/font compiler in the exporter.
    path = path.absolute()
    if any(p.is_symlink() for p in (path, *path.parents)) or not path.is_file():
        fail('native labels package must be a regular non-symlink file')
    with path.open('rb') as stream:
        check_native_labels_prefix(stream.read(8), path.stat().st_size)
    return path


def caption_rasterizer_notice(header: bytes) -> bytes:
    # The upstream header ends with one block carrying both license options.
    _, start, block = header.replace(b'\r\n', b'\n').rpartition(b'\n/*\n')
    if not start or not block.endswith(b'\n*/\n'):
        fail('missing stb_truetype license block')
    notice = block[:-3]
    if hashlib.sha256(notice).hexdigest() != CAPTION_RASTERIZER_NOTICE_SHA256:
        fail('stb_truetype license content mismatch')
    return notice


CORE_AUDIO_CMAKE = 'core/cmake/PS2NativeRuntime.cmake'
CORE_SCENE_CMAKE = 'core/engine/native_scene.cmake'
ADAPTER_SCENE_CMAKE = 'engine/CMakeLists.txt'
FLAC_NOTICE = 'licenses/runtime/dr_flac-LICENSE.txt'


def runtime_cpp_attached(name: str, cmake: str, core_cmake: str, scene_cmake='', adapter_scene='') -> bool:
    # Core sources are attached by reviewed CMake functions, not duplicated in
    # the adapter's source list. Never execute archive-supplied CMake.
    consumer = re.sub(r'(?m)#.*$', '', cmake)
    if not name.startswith('core/'):
        return name in consumer
    audio = name in ('core/runtime/src/iop/native_adx.cpp',
                     'core/runtime/src/iop/native_lossless_music.cpp')
    owner = 'ps2_attach_audio_sources' if audio else 'ps2_attach_runtime'
    target = 'ps2runtime'
    if name.startswith('core/engine/'):
        core_cmake = scene_cmake
        owner = 'ps2_attach_effect_renderer'
        if name in ('core/engine/hse_geometry.cpp', 'core/engine/effect_wave.cpp'):
            if not (re.search(r'(?m)^\s*add_subdirectory\(engine\b', consumer) and
                    re.search(r'add_library\(ps2runtime\s+STATIC\s+\$<TARGET_OBJECTS:at1_engine_objects>', consumer)):
                return False
            owner, target = 'ps2_attach_sprite_geometry', 'at1_engine_objects'
            consumer = re.sub(r'(?m)#.*$', '', adapter_scene)
    if not re.search(r'(?m)^\s*' + owner + r'\(' + target + r'\)', consumer):
        return False
    shared = re.sub(r'(?m)#.*$', '', core_cmake)
    body = re.search(r'(?ms)^function\(' + owner + r' target\)\s*(.*?)^endfunction\(\)', shared)
    if body is None:
        return False
    expected = ('"${CMAKE_CURRENT_FUNCTION_LIST_DIR}/' + name.removeprefix('core/engine/') + '"'
                if name.startswith('core/engine/') else
                '"${PS2_RUNTIME_ROOT}/' + name.removeprefix('core/') + '"' if audio
                else '"${src}/' + name.removeprefix('core/runtime/src/') + '"')
    target_sources = re.search(r'(?s)target_sources\(\$\{target\}\s+PRIVATE\s+(.*?)\)', body[1])
    return bool(target_sources and expected in target_sources[1])


def validate_native_sources(args, bound: dict) -> dict:
    builder = build_helper()
    cmake = contained(args.runtime_source, 'CMakeLists.txt').read_text()
    core_cmake = contained(args.runtime_source, CORE_AUDIO_CMAKE).read_text()
    scene = tuple(contained(args.runtime_source, path).read_text() for path in (CORE_SCENE_CMAKE, ADAPTER_SCENE_CMAKE))
    result = builder.bind_native_sources(args.project, args.runtime_source)
    for name in (*_NATIVE_SOURCES.RUNTIME_MODULES,
                 *ADX_SOURCES, *builder.FMV_PRODUCER_HEADERS, *_NATIVE_SOURCES.SCENE_CAMERA_HEADERS):
        source = contained(args.runtime_source, name)
        if digest(source) != bound.get(name):
            fail('native runtime source binding missing: ' + name)
        if name.endswith('.cpp') and not runtime_cpp_attached(name, cmake, core_cmake, *scene):
            fail('native source absent from runtime CMake consumer: ' + name)
    for name in COMPONENT_CONSUMERS:
        if digest(contained(args.runtime_source, name)) != bound.get(name):
            fail('native component game-data consumer absent from runtime binding: ' + name)
    for name in ('tools/native_sources.py', *SLICE_TOOLS, *COMPONENT_TOOLS, *native_compiler_tools()):
        contained(args.project, name)
    for name in screen_source_paths(args.project):
        if name.startswith('upstream/runtime/'):
            contained(args.runtime_source, name.removeprefix('upstream/runtime/'))
        else:
            contained(args.project, name)
    # The Rust Vulkan crate owns shader sources; its complete inventory is
    # already bound by the runtime source manifest. Verify the actual consumer.
    shader_registry = contained(args.runtime_source, 'core/engine/vulkan/build.rs').read_text()
    if 'raster_color.frag' not in shader_registry:
        fail('native raster shader absent from Vulkan build registry')
    return result


def native_compilation(args, native, payload):
    """Publish the single immutable compilation selected by the native build."""
    generated = Path(native.get('generated', ''))
    record = build_helper().read_native_compilation(generated, native, args.project)
    receipt = contained(generated, COMPILATION_RECEIPT)
    payload.file(generated, COMPILATION_RECEIPT, 'diagnostics/build/' + COMPILATION_RECEIPT)
    return record, binding(receipt)


def system_hook_sources(record: dict, canonical: dict):
    """Validate the UI module owner against the canonical project sources."""
    expected = {name: canonical.get(name) for name in _NATIVE_SOURCES.UI_INSTRUMENTATION_SOURCES}
    if (not isinstance(record.get('system_widgets'), dict)
            or any(not isinstance(value, str) or not SHA.fullmatch(value) for value in expected.values())
            or record.get('module_sources') != expected):
        fail('UI instrumentation module source binding mismatch')


def verify_compilation_semantics(compilation, provenance, bound):
    """Validate hook meaning once, independently of archive or build-directory storage."""
    builder = build_helper()
    stages = compilation['stages']
    canonical = provenance['canonical_native_sources']
    tools = provenance['native_slice_tools']
    profile = provenance['ui_source_profile']['profile']
    ui = stages['ui_text']
    if not builder.matches_ui_profile(ui, profile):
        fail('UI source profile archive transform mismatch')
    system_hook_sources(ui, canonical)
    resource = provenance['resource_manifest']
    resource_helper = builder.resource_profile()
    selected = (RESOURCE_SELECTION,) if RESOURCE_SELECTION in resource['sources'] else ()
    resource_inputs = (*resource_helper.BUILD_INPUTS, *resource_helper.DISC_INPUTS,
                       *edited_resource_tools(resource['package']), *selected)
    source_pins = {**canonical, **{'upstream/runtime/' + name: value for name, value in bound.items()}}
    for pins in (source_pins, tools, provenance['ui_source_profile']['sources'],
                 provenance['texture_label_source_files']):
        for name, expected in pins.items():
            actual = compilation['sources'].get(name)
            if actual is not None and actual != (expected.get('sha256') if isinstance(expected, dict) else expected):
                fail('native compilation source provenance drift: ' + name)
    elf_sha = provenance.get('accepted_elf_sha256')
    for mode in ('resource', 'audio'):
        stage = stages[mode]
        adapters = archive_slice_adapters(mode, source_pins, tools, resource_inputs)
        if (stage.get('format') != builder.SLICE_FORMATS[mode]
                or stage.get('adapter_sources') != adapters
                or stage.get('input', {}).get('elf_sha256') != elf_sha
                or not isinstance(stage.get('hooks'), dict)
                or stage['hooks'].keys() != (resource_hook_pcs() if mode == 'resource' else audio_hook_pcs())):
            fail('native slice archive transform receipt mismatch: ' + mode)
    authored = native_transform('authored_effect')
    effect = stages['authored_effect']
    units = effect.get('units')
    if (effect.get('format') != authored.FORMAT or effect.get('slice') != authored.PRODUCTION
            or effect.get('elf_sha256') != elf_sha or not isinstance(units, dict)
            or set(units) != authored.PRODUCTION_UNITS
            or any(not isinstance(change, dict) or set(change) != {'before', 'after'}
                   or any(not isinstance(value, str) or not SHA.fullmatch(value) for value in change.values())
                   for change in units.values())):
        fail('native authored effect archive transform receipt mismatch')
    label = stages['texture_label']
    label_sources = provenance['texture_label_source_files']
    profile_sha = label_sources[builder.TEXTURE_LABEL_PROFILE]['sha256']
    modules = (*_NATIVE_SOURCES.TEXTURE_LABEL_NATIVE_SOURCES, 'native/at1_native_ui.hpp')
    if (not builder.valid_texture_label_hooks(label)
            or label.get('module_sources') != {name: canonical[name] for name in modules}
            or label.get('profile_sha256') != profile_sha
            or label.get('input', {}).get('profile_sha256') != profile_sha
            or label.get('input', {}).get('elf_sha256') != elf_sha):
        fail('texture-label archive transform/profile mismatch')
    screen = stages['screen']
    if (screen.get('format') != 'at1-screen-unit-output-v1'
            or set(screen.get('module_sources', {})) != set(screen_source_paths())
            or screen.get('input', {}).get('elf_sha256') != elf_sha):
        fail('native screen source/ELF binding drift')


def non_source_member(name: str) -> bool:
    if name in SOURCE_AGENT_DOCS:
        return False
    return (Path(name).suffix.lower() in FORBIDDEN_SUFFIXES
            or bool({'.github', 'game-data'}.intersection(PurePosixPath(name.casefold()).parts[:-1]))
            or re.fullmatch(r'(?:unit_[0-9a-fA-F]{4}|table)\.cpp', Path(name).name) is not None)


def included_upstream_source(name: str) -> bool:
    # Use the same source-only boundary for creation and archive readback.
    return '/shadercache/' not in name


def add_source_tree(payload: Payload, root: Path, identity: dict, prefix: str):
    names = set(verified_source_files(identity))
    for name in sorted(names):
        safe_name(name)
        if not included_upstream_source(name):
            continue
        if non_source_member(name):
            fail('non-source upstream member: ' + name)
        payload.file(root, name, prefix + '/' + name)


def campaign_source_files(present, read):
    if not all(present(name) for name in CAMPAIGN_SOURCE_FILES):
        fail('campaign SOURCE requires both authored targets and their compiler and README')
    # Always use the verifier's local trusted compiler, never code from the ZIP.
    # API callers may have imported the exporter without tools on sys.path.
    sys.path.insert(0, str(Path(__file__).resolve().parent))
    try:
        from compile_campaign_targets import validate_authored_targets
    finally:
        sys.path.pop(0)
    validate_authored_targets(*(decode_json(read(name), name) for name in CAMPAIGN_TARGETS))
    return CAMPAIGN_SOURCE_FILES


def add_project_sources(payload: Payload, project: Path, *, exclude=()):
    roots = {'tools', 'tests', 'native', 'src', 'config', 'docs', 'localization', 'third_party'}
    # Top-level Markdown and notices are eligible, but only these directories
    # contribute project sources. In particular, never walk Git objects, local
    # compiler workspaces, retail data, or the separately bound upstream tree.
    paths = list(project.iterdir())
    for directory in tuple(paths):
        if directory.name in roots and not directory.is_symlink() and directory.is_dir():
            paths.extend(directory.rglob('*'))
    paths.sort()
    import_dirs = {path.parent for path in paths if path.name.casefold() in (COMPONENT_LAYOUT, 'disc.at1pak')}
    import_dirs.discard(project)
    for path in paths:
        name = path.relative_to(project).as_posix()
        parts = path.relative_to(project).parts
        if name in exclude or '__pycache__' in parts or any(x.startswith('.') for x in parts):
            continue
        if 'game-data' in {part.casefold() for part in parts[:-1]} or import_dirs.intersection(path.parents):
            continue
        if path.is_symlink():
            if parts[0] in roots:
                fail('symlink source refused: ' + name)
            continue
        if not path.is_file() or name in payload.files:
            continue
        # Vendored headers may carry LICENSE.MIT, COPYING.vendor or extensionless
        # NOTICE files. Keep those alongside their source without admitting
        # original game/binary suffixes merely because of a license-like name.
        notice = (re.match(r'^(?:licen[cs]e|copying|copyright|notices?)(?:[.-]|$)', path.name, re.IGNORECASE) is not None
                  and not non_source_member(name))
        if len(parts) == 1:
            # Distribution notices describe this archive and are generated below.
            if path.name.casefold() == 'notices.md':
                continue
            selected = path.suffix == '.md' or notice
        else:
            cpp_test_template = parts[0] == 'tests' and path.name.endswith('.cpp.in')
            selected = parts[0] in roots and (path.suffix.lower() in SOURCE_SUFFIXES or cpp_test_template or notice)
            if parts[0] == 'localization':
                selected = path.suffix == '.md'  # workbook/data are deliberately private
        if not selected:
            continue
        if any(x.casefold() in {'private', 'generated', 'overlays', 'workbook', 'packets', 'artifacts', 'target'} for x in parts):
            continue
        if re.fullmatch(r'(?:unit_[0-9a-fA-F]{4}|table)\.cpp', path.name):
            fail('generated game C++ in project source roster: ' + name)
        payload.file(project, name)


def add_notices(payload: Payload, args):
    payload.file(args.runtime_source, 'LICENSE', 'licenses/runtime/LICENSE')
    payload.file(args.runtime_source, 'runtime/src/ipu/NOTICE', 'licenses/runtime/ipu-NOTICE')
    if (args.runtime_source / 'core/runtime/src/render/gpu/at1_hd_xxhash.h').is_file():
        header = contained(args.runtime_source, 'core/runtime/src/render/gpu/at1_hd_xxhash.h').read_bytes()
        end = header.find(b'*/')
        if not header.startswith(b'/*') or end < 0 or b'BSD 2-Clause License' not in header[:end]:
            fail('missing xxHash BSD notice')
        payload.add('licenses/runtime/xxhash-LICENSE.txt', header[:end + 2] + b'\n')
    payload.file(args.runtime_source, 'core/' + FLAC_NOTICE, FLAC_NOTICE)
    if args.player:
        for name in ('LICENSE.TXT', 'x86_64-w64-mingw32/share/mingw32/COPYING.MinGW-w64-runtime.txt',
                     'x86_64-w64-mingw32/share/mingw32/COPYING.winpthreads.txt'):
            payload.file(args.mingw_root, name, 'licenses/llvm-mingw/' + name)
        payload.file(args.sdl_root, 'include/SDL2/SDL.h', 'licenses/SDL2/SDL.h')
        # The Vulkan static archive and its dependencies ship with a notice inventory.
        for name in ('LICENSE.MIT', 'LICENSE.APACHE', 'NOTICE'):
            if contained(args.vulkan_notices, name).stat().st_size == 0:
                fail('empty Vulkan notice: ' + name)
        payload.tree(args.vulkan_notices, 'licenses/vulkan')


def inventory_dependencies(payload: Payload) -> dict:
    images = {name: path for name, path in payload.files.items() if Path(name).suffix.lower() in {'.exe', '.dll'}}
    tool = build_helper().load_tool(Path(__file__).with_name('windows_toolchain.py'))
    result = {name: {**info, 'resolutions': resolutions}
              for name, info, resolutions in tool.dependency_records(images)}
    result['dynamic_loads'] = {'vulkan': 'Vulkan 1.3+ loader; ash/gpu-allocator linked in the native renderer',
                               'live_compilers': 'EE/VU live compilation disabled at game startup',
                               'limits': 'PE closure is not a GPU/audio/gameplay/Proton acceptance test'}
    return result


def require_component_data_input(root: Path):
    if any(path.is_symlink() for path in (root, *root.parents)) or not root.is_dir():
        fail('--game-data requires a real imported component directory without symlink ancestors; use build_component_data.py')
    if any(p.suffix.casefold() in RETIRED_DISC_SUFFIXES for p in root.iterdir()):
        fail('PAK/ISO cannot be bundled as game data; import with build_component_data.py')
    if not (root / COMPONENT_LAYOUT).is_file():
        fail('--game-data requires disc.at1layout; import with build_component_data.py')
    contained(root, COMPONENT_LAYOUT)


def component_tools(project: Path):
    """Load the selected importer and resolve all of its dependencies from the same project."""
    previous = {}

    def load(name, relative):
        spec = importlib.util.spec_from_file_location(name, contained(project, relative))
        if spec is None or spec.loader is None:
            fail('game-data producer cannot be loaded: ' + relative)
        module = importlib.util.module_from_spec(spec)
        previous[name] = sys.modules.get(name)
        sys.modules[name] = module
        spec.loader.exec_module(module)
        return module

    try:
        # Bind ordinary imports to the same explicit project as the producer,
        # not the exporter's own tools/ or an ambient module of the same name.
        for path in COMPONENT_IMPORTS:
            load(Path(path).stem, path)
        return load('_at1_package_game_data_validator', COMPONENT_BUILDER)
    finally:
        for name, old in previous.items():
            if old is None:
                sys.modules.pop(name, None)
            else:
                sys.modules[name] = old


def validate_component_data_dir(root: Path, project: Path) -> dict:
    return component_tools(project).validate_component_data_dir(root)


@cache
def component_verifier():
    """Only trusted local tooling may interpret an archive."""
    return component_tools(PROJECT)


def valid_positive_binding(value):
    return (isinstance(value, dict) and set(value) == {'size', 'sha256'}
            and type(value['size']) is int and value['size'] > 0
            and isinstance(value['sha256'], str) and SHA.fullmatch(value['sha256']) is not None)


LOOSE_PREFIX = 'game-data/assets/loose-resources/'
# Ordered path, size and content identity of the two retail roots plus indexes
# and exporter receipt. Independent of ZIP order, compression and host paths.
LOOSE_INVENTORY = 'f3649ee46e65ca4c0d9e5d5553e20bf686fe3c7894958b4e30c2aa8f5d65177c'


def loose_inventory(files):
    rows = sorted((name[len(LOOSE_PREFIX):], item['size'], item['sha256'])
                  for name, item in files.items() if name.startswith(LOOSE_PREFIX))
    if hashlib.sha256(json.dumps(rows, separators=(',', ':')).encode('ascii')).hexdigest() != LOOSE_INVENTORY:
        fail('loose title/battle resource inventory mismatch')
    return LOOSE_INVENTORY


def add_component_data(payload: Payload, provenance: dict, root: Path, project: Path, elf_sha256: str):
    record = validate_component_data_dir(root, project)
    verifier = component_verifier()
    logical = record.get('logical_bytes')
    rows = record.get('files')
    if (type(record.get('schema')) is not int or record['schema'] != 2
            or type(logical) is not int or logical <= 0 or logical % 2048
            or not isinstance(rows, list)
            or not (3 <= len(rows) <= verifier.MAX_ROWS + 2 + verifier.streams.COUNT + verifier.rpk.COUNT
                    + len(verifier.program_image.PATHS))):
        fail('invalid game-data producer inventory')
    sources = {}
    for row in rows:
        if (not isinstance(row, dict) or set(row) != {'path', 'size', 'sha256'}
                or not isinstance(row['path'], str) or row['path'] in sources
                or type(row['size']) is not int or row['size'] <= 0
                or not isinstance(row['sha256'], str) or not SHA.fullmatch(row['sha256'])):
            fail('invalid game-data payload record')
        sources[row['path']] = {'size': row['size'], 'sha256': row['sha256']}
    if (not {*COMPONENT_BOOT_FILES, 'manifest.json'} <= sources.keys()
            or 'boot.elf' in sources or record.get('elf_sha256') != elf_sha256):
        fail('game-data boot ELF/runtime source mismatch')
    with contained(root, COMPONENT_LAYOUT).open('rb') as stream:
        if stream.read(9) != b'AT1LAY01\n':
            fail('game-data layout magic mismatch')
    for name in sources:
        if PurePosixPath(name).suffix.casefold() in RETIRED_DISC_SUFFIXES:
            fail('retired PAK/ISO game-data payload: ' + name)
        target = 'game-data/' + name
        payload.add(target, contained(root, name), verified_binding=sources[name])
    provenance['game_data'] = {'format': COMPONENT_FORMAT, 'logical_bytes': logical,
        'files': {'game-data/' + name: row for name, row in sources.items()},
        'producer_sources': {name: binding(contained(project, name))
                             for name in (*COMPONENT_TOOLS, *COMPONENT_READERS)}}


def texture_locale_manifest(data: bytes) -> dict:
    """Strict bounded manifest contract; parsing is NOT 90-minute coverage proof."""
    if not 1<=len(data)<=8<<20:
        fail('texture localization manifest size bound')
    def unique(pairs):
        d={}
        for k,v in pairs:
            if k in d: fail('duplicate texture localization JSON key')
            d[k]=v
        return d
    doc=json.loads(data,object_pairs_hook=unique)
    if (not isinstance(doc,dict) or doc.get('format')!='at1-texture-localization-v1'
            or doc.get('locale')!='ru' or doc.get('elf_sha256')!=RESOURCE_ELF_SHA
            or not isinstance(doc.get('textures'),list) or not 1<=len(doc['textures'])<=4096):
        fail('texture localization format/locale/ELF/nonempty inventory')
    seen=set()
    def integer(v,lo,hi): return type(v) is int and lo<=v<=hi
    for row in doc['textures']:
        if not isinstance(row,dict) or set(row)!={'key','path','size','sha256','width','height','source_width','source_height','source','text_regions'}:
            fail('texture localization row fields')
        key=row['key']
        if not isinstance(key,str) or not re.fullmatch(r'[0-9a-f]{1,16}(?:-[0-9a-f]{1,16})?(?:-r[0-9]+x[0-9]+)?-[0-9a-f]{8}',key):
            fail('texture localization normalized key')
        parts=key.split('-');bits=int(parts.pop(),16);psm=bits&63
        region=parts.pop() if parts[-1].startswith('r') else None
        palette=psm in (0x13,0x14,0x1b,0x24,0x2c)
        if (bits&(1<<14) or len(parts)!=(2 if palette else 1)
                or any(p!=format(int(p,16),'x') for p in parts)
                or (not palette and psm not in (0,1,2,10,48,49,50,58))):
            fail('texture localization key alias/PSM')
        if region:
            w,h=map(int,region[1:].split('x'))
            if region!=f'r{w}x{h}' or max(w,h)>65535 or not (w or h):
                fail('texture localization region alias/bounds')
        if key in seen or row['path']!='textures/'+key+'.dds':
            fail('texture localization duplicate key/path alias')
        seen.add(key);safe_name(row['path'])
        if (not integer(row['size'],128,64<<20) or not isinstance(row['sha256'],str) or not SHA.fullmatch(row['sha256'])
                or any(not integer(row[n],1,8192) for n in ('width','height','source_width','source_height'))):
            fail('texture localization digest/dimension/integer bounds')
        source=row['source']
        if (not isinstance(source,dict) or not integer(source.get('root_ordinal'),0,0x7fffffff)
                or not isinstance(source.get('root_name'),str)
                or not isinstance(source.get('extent_sha256'),str) or not SHA.fullmatch(source['extent_sha256'])):
            fail('texture localization source provenance')
        safe_name(source['root_name'])
        ordinal,name=source.get('member_ordinal'),source.get('member_name')
        if ordinal is not None or name is not None:
            if not integer(ordinal,0,0x7fffffff) or not isinstance(name,str):fail('texture localization member provenance')
            safe_name(name)
        for name,value in source.items():
            if name.endswith(('_sector','_offset','_size','_bytes')) and not integer(value,0,0x7fffffffffffffff):
                fail('texture localization source extent bounds')
        regions=row['text_regions']
        if not isinstance(regions,list) or not 1<=len(regions)<=256:fail('texture localization nonempty text regions')
        for text in regions:
            if (not isinstance(text,dict) or set(text)!={'ja','ru','rect'} or any(
                not isinstance(text.get(n),str) or not text[n].strip() or len(text[n])>4096 or any(ord(c)<32 for c in text[n]) for n in ('ja','ru'))):
                fail('texture localization text region labels')
            rect=text['rect']
            if (not isinstance(rect,list) or len(rect)!=4 or any(not integer(v,0,8192) for v in rect)
                    or not rect[2] or not rect[3] or rect[0]+rect[2]>row['source_width'] or rect[1]+rect[3]>row['source_height']):
                fail('texture localization text region bounds')
    if sum(row['size'] for row in doc['textures'])>256<<20:fail('texture localization total byte bound')
    return doc


def texture_bank_directory(rows):
    entries=[]
    for row in rows:
        key=row['key'].encode('ascii')
        entries.append(struct.pack('<II',len(key),row['size'])+key)
    index=b''.join(entries)
    if len(index)>1<<20:fail('localized texture bank directory exceeds limit')
    return struct.pack('<8sII',b'AT1DDS01',len(entries),len(index))+index


def stream_texture_member(row, source, bank_hash, output=None):
    digest = hashlib.sha256()
    remaining = row['size']
    header = source.read(128)
    chunk = header
    while chunk:
        digest.update(chunk)
        bank_hash.update(chunk)
        if output is not None:
            output.write(chunk)
        remaining -= len(chunk)
        if not remaining:
            break
        chunk = source.read(min(remaining, 1 << 20))
    if remaining or digest.hexdigest() != row['sha256']:
        fail('localized texture content/receipt drift: ' + row['key'])
    if (len(header) != 128 or header[:4] != b'DDS ' or struct.unpack_from('<I', header, 4)[0] != 124 or
            struct.unpack_from('<II', header, 12) != (row['height'], row['width'])):
        fail('localized texture DDS header/dimensions')


class TextureBank:
    def __init__(self, root, rows):
        self.root = root
        self.rows = sorted(rows, key=lambda row: row['key'])

    def write(self, output):
        directory = texture_bank_directory(self.rows)
        bank_hash = hashlib.sha256(directory)
        if output is not None:
            output.write(directory)
        size = len(directory)
        for row in self.rows:
            with contained(self.root, row['path']).open('rb') as source:
                stream_texture_member(row, source, bank_hash, output)
                if source.read(1):
                    fail('localized texture content/receipt drift (extent changed): ' + row['key'])
            size += row['size']
        return {'size': size, 'sha256': bank_hash.hexdigest()}


def add_texture_localization(payload,provenance,args,native):
    root=getattr(args,'texture_localization',None)
    if root is None:return
    if not args.player or native.get('elf_sha256')!=RESOURCE_ELF_SHA:
        fail('--texture-localization requires exact-retail native PLAYER')
    path=contained(root,'texture-localization.json')
    doc=texture_locale_manifest(path.read_bytes())
    payload.file(root,'texture-localization.json',TEXTURE_LOCALE_MANIFEST)
    payload.add(TEXTURE_LOCALE_BANK, TextureBank(root, doc['textures']))
    files={name:payload.inventory[name] for name in (TEXTURE_LOCALE_MANIFEST,TEXTURE_LOCALE_BANK)}
    paths=list(root.rglob('*'))
    if any(p.is_symlink() for p in paths):fail('texture localization symlink refused')
    actual={p.relative_to(root).as_posix() for p in paths if p.is_file()}
    if actual!={'texture-localization.json',*(row['path'] for row in doc['textures'])}:
        fail('texture localization directory inventory mismatch')
    provenance['texture_localization']={'format':'at1-texture-localization-v2','locale':'ru',
        'elf_sha256':RESOURCE_ELF_SHA,'files':files,'coverage_verified':False}


def validate_package_options(args) -> bool:
    # The production archive has one native renderer and one embedded entry.
    if any(getattr(args, key, None) is not None for key in ('gs_source', 'gs_binding', 'gs_build', 'launcher_build')):
        fail('retired external GS/sidecar launcher package input')
    if getattr(args, 'renderer', None) is not None:
        fail('retired renderer selection; the native PC renderer is always used')
    ru_requested = validate_ru_options(args)
    native_resources = getattr(args, 'native_resources', None)
    if native_resources is not None and not args.player:
        fail('--native-resources is PLAYER-only; original fonts never enter SOURCE')
    if getattr(args, 'texture_localization', None) is not None and not args.player:
        fail('--texture-localization is PLAYER-only')
    game_data = getattr(args, 'game_data', None)
    component_data = game_data is not None
    loose = getattr(args, 'loose_resources', None)
    if loose is not None and not (args.player and component_data):
        fail('--loose-resources requires a component PLAYER')
    if component_data:
        if not args.player:
            fail('--game-data is native PLAYER-only')
        require_component_data_input(game_data)
    return ru_requested


def native_hd_receipt(canonical):
    return {'environment': 'PS2_NATIVE_TEXTURES', 'backend': 'native-vulkan',
            'source_files': {name: canonical[name] for name in HD_NATIVE_SOURCES}}


def package_provenance(args, runtime, native, bound):
    canonical_sources = validate_native_sources(args, bound)
    if args.player and native.get('canonical_native_sources') != canonical_sources:
        fail('complete native producer/source inventory mismatch')
    builder = build_helper()
    provenance = {
        'build_profile': 'at1-native-pc-v1',
        'runtime_source': runtime,
        'producer_receipts': {},
        'canonical_native_sources': canonical_sources,
        'ui_source_profile': builder.ui_profile_binding(args.project),
        'resource_manifest': builder.resource_manifest_binding(args.project),
        'texture_label_source_files': builder.texture_label_source_files(args.project),
    }
    if not args.player:
        provenance['component_data_tools'] = {name: binding(contained(args.project, name)) for name in COMPONENT_TOOLS}
    selected = (RESOURCE_SELECTION,) if (args.project / RESOURCE_SELECTION).exists() else ()
    tool_paths = slice_tool_inventory(builder.resource_profile(), provenance['resource_manifest']['package'], selected)
    provenance['native_slice_tools'] = {n: binding(contained(args.project, n)) for n in sorted(tool_paths)}
    return provenance


def add_shared_files(payload, args, provenance, bound):
    cursor_files = CURSOR_FILES if 'host/at1_cursor.hpp' in bound else ()
    if cursor_files:
        if 'cmake/embed-cursors.cmake' not in bound:
            fail('native cursor source requires the embedded cursor producer')
        provenance['cursor_assets'] = {name: binding(contained(args.project, name)) for name in cursor_files}
        if not args.player:
            for name in (*cursor_files, 'assets/cursors/at1-crystal.svg'):
                payload.file(args.project, name)
            contained(args.project, 'tools/build_input_cursor.py')
    if args.runtime_binding is not None:
        provenance['runtime_binding'] = binding(args.runtime_binding)
    provenance['font_assets'] = validate_fonts(args.project, payload)
    if not args.player:
        payload.file(args.project, build_helper().font_profile_tools().TOOL)
    validate_defaults(args.project)
    provenance['canonical_launcher_defaults'] = binding(contained(args.project, 'config/launcher-defaults.ini'))
    for name in READER_FILES:
        if name == 'config/launcher-defaults.ini' and args.player and args.textures is not None:
            payload.add(name, player_defaults(args.project, args.textures))
            provenance['personalized_ini_keys'] = ['textures']
        else:
            payload.file(args.project, name)
    for name in (*SETTINGS_DOCS, *JAPANESE_PACK):
        payload.file(args.project, name)
    add_notices(payload, args)


def add_player_runtime(payload, args, native, provenance, compilation, bound):
    canonical_sources = provenance['canonical_native_sources']
    font_assets = provenance['font_assets']
    elf_hash = native.get('elf_sha256', '')
    if elf_hash != RESOURCE_ELF_SHA:
        fail('embedded Windows startup requires the exact retail ELF')
    if native.get('font_assets') != font_assets:
        fail('font profile producer/canonical asset binding mismatch')
    add_runtime_payload(payload, args.runtime_build, native, RUNTIME_FILES, font_assets)
    if 'cursor_assets' in provenance and native.get('cursor_assets') != provenance['cursor_assets']:
        fail('cursor producer/canonical asset binding mismatch')
    # The full compilation was already read for this pass. Its UI stage
    # is checked below and again from the completed archive.
    if provenance['ui_source_profile'] != native.get('ui_source_profile'):
        fail('UI source profile producer binding mismatch')
    provenance['accepted_elf_sha256'] = native['elf_sha256']
    verify_compilation_semantics(compilation, provenance, bound)
    header = contained(args.project, CAPTION_RASTERIZER_HEADER).read_bytes()
    source_sha = canonical_sources[CAPTION_RASTERIZER_HEADER]
    if hashlib.sha256(header).hexdigest() != source_sha:
        fail('stb_truetype license source binding mismatch')
    payload.add(CAPTION_RASTERIZER_NOTICE, caption_rasterizer_notice(header))
    provenance['caption_rasterizer_notice'] = {
        'source_sha256': source_sha, 'file': payload.inventory[CAPTION_RASTERIZER_NOTICE]}
    if native.get('resource_manifest') != provenance['resource_manifest']:
        fail('native resource manifest producer binding mismatch')
    expected_hd = native_hd_receipt(canonical_sources)
    if native.get('native_hd') != expected_hd:
        fail('native HD producer receipt/source mismatch')
    provenance['native_hd'] = expected_hd


def launcher_inputs(project, native, canonical_sources):
    font_tools = build_helper().font_profile_tools()
    font_reader_sha = canonical_sources[font_tools.READER]
    sources = native.get('entrypoint_source_files')
    if not isinstance(sources, dict) or not EMBEDDED_ENTRY_SOURCES <= set(sources):
        fail('public startup source inventory incomplete')
    if sources.get(font_tools.READER) != font_reader_sha or font_tools.TOOL not in sources:
        fail('font profile launcher producer/source inventory mismatch')
    if sources.get('native/at1_player_settings.hpp') != canonical_sources['native/at1_player_settings.hpp']:
        fail('in-game settings producer/source inventory mismatch')
    for name, expected in sources.items():
        if digest(contained(project, name)) != expected:
            fail('launcher source binding drift: ' + name)
    return {'build_driver': {k: native['build_driver'][k] for k in ('size', 'sha256')},
            'launcher_sources': sources}


def add_player_data(payload, args, provenance):
    elf_sha = provenance['accepted_elf_sha256']
    native_resources = getattr(args, 'native_resources', None)
    game_data = getattr(args, 'game_data', None)
    loose = getattr(args, 'loose_resources', None)
    if native_resources is not None:
        selected = provenance.get('resource_manifest', {}).get('package', {})
        if elf_sha != selected.get('elf_sha256') or 'native_compilation' not in provenance:
            fail('native resource package requires verified manifest/native slice producer')
        blob = contained(native_resources, 'fonts.at1res')
        blob_binding = {'size': selected['blob_bytes'], 'sha256': selected['blob_sha256']}
        check_binding(blob, blob_binding, 'selected native resource blob')
        resource = {'format': 'at1-native-resources-v1', 'elf_sha256': selected['elf_sha256'],
            'blob': blob_binding, 'producer': binding(contained(args.project, resource_producer_tool(selected)))}
        payload.add(NATIVE_FONT_BLOB, blob, verified_binding=blob_binding)
        provenance['native_resources'] = resource
    if game_data is not None:
        add_component_data(payload, provenance, game_data, args.project, elf_sha)
    if loose is not None:
        if elf_sha != RESOURCE_ELF_SHA or 'native_compilation' not in provenance:
            fail('loose resources require the retail resource hook')
        payload.tree(loose, LOOSE_PREFIX[:-1])
        provenance['loose_resources'] = loose_inventory(payload.inventory)


def read_ru_text(path: Path, label: str, limit: int) -> bytes:
    path = path.absolute()
    if any(p.is_symlink() for p in (path, *path.parents)) or not path.is_file():
        fail(label + ' must be a regular non-symlink file')
    with path.open('rb') as stream:
        return stream.read(limit + 1)


def add_ru_payload(payload, args, provenance):
    for key, name, magic, limit in RU_PACKAGES:
        payload.add(name, ru_package(getattr(args, key), magic, limit))
    provenance['ru_player_packages'] = {name: payload.inventory[name] for _, name, *_ in RU_PACKAGES}
    if getattr(args, 'ru_opening_edits', None) is not None:
        content = read_ru_text(args.ru_opening_edits, 'RU opening edits', RU_OPENING_EDITS_LIMIT)
        validate_ru_opening_edits(content, payload.inventory[RU_PACKAGES[0][1]]['sha256'])
        payload.add(RU_OPENING_EDITS, content)
        payload.file(args.project, RU_OPENING_EDITS_DOC)
        provenance['ru_opening_edits'] = payload.inventory[RU_OPENING_EDITS]
    if getattr(args, 'native_labels_package', None) is not None:
        path = native_labels_package(args.native_labels_package)
        payload.add(TEXTURE_LABEL_PACKAGE, path)
        payload.file(args.project, TEXTURE_LABEL_FONT_LICENSE, TEXTURE_LABEL_PLAYER_LICENSE)
        provenance['native_labels_package'] = {
            'format': NATIVE_LABEL_PROVENANCE, 'file': payload.inventory[TEXTURE_LABEL_PACKAGE],
            'producer': provenance['texture_label_source_files'][TEXTURE_LABEL_PRODUCER]}
    if getattr(args, 'ru_battle_text', None) is not None:
        sources = provenance['project_build_inputs']['launcher_sources']
        parser_sha = provenance['canonical_native_sources'].get(RU_BATTLE_TEXT_HEADER)
        if not parser_sha or sources.get(RU_BATTLE_TEXT_HEADER) != parser_sha:
            fail('RU battle text requires a bound runtime and launcher parser')
        content = read_ru_text(args.ru_battle_text, 'RU battle text', RU_BATTLE_TEXT_LIMIT)
        validate_ru_battle_text(content)
        payload.add(RU_BATTLE_TEXT, content)
        payload.file(args.project, RU_BATTLE_TEXT_DOC)
        provenance['ru_battle_text'] = payload.inventory[RU_BATTLE_TEXT]


def add_source_payload(payload, args, provenance):
    for name in campaign_source_files(
            lambda n: (args.project / n).exists() or (args.project / n).is_symlink(),
            lambda n: contained(args.project, n).read_bytes()):
        payload.file(args.project, name)
    for name in provenance.get('texture_label_source_files', {}):
        if name.startswith('localization/'):
            payload.file(args.project, name)
    # Keep the maintained commands and anchors verbatim in a relocated SOURCE.
    payload.file(args.project, 'SOURCE-BUILD.md')
    # These instructions are source; adjacent workflows and retail data are not.
    for name in SOURCE_AGENT_DOCS:
        payload.file(args.project, name)
    add_project_sources(payload, args.project, exclude={'config/gs-portable-source-binding.json', 'config/gs-external-source-binding.json'})
    add_source_tree(payload, args.runtime_source, provenance['runtime_source'], 'upstream/runtime')
    return {'compile_time_only': ['Clang/llvm-mingw', 'CMake', 'Ninja', 'Python 3.10+', 'SDL2 2.32.10 devel',
                                  'Rust 1.93+, libclang, native Vulkan ash/gpu-allocator (Cargo.lock), glslangValidator and spirv-val'],
            'original_game': 'matching boot.elf for code regeneration; import component data offline for runtime use',
            'reproducibility': 'source/input provenance; not a bit-for-bit reproducible binary claim'}


def add_distribution_notice(payload, player, provenance):
    payload.add('NOTICES.md', (
        '# Distribution notices\n\n'
        'This is an unofficial native port. The supplied original ISO and external HD pack are never modified or copied.\n'
        + ('PLAYER includes explicitly imported native component data under game-data/.\n'
           if 'game_data' in provenance else 'No disc data is included; supply an imported component directory to run the PLAYER.\n'
           if player else 'Original game data is not included in SOURCE.\n')
        + 'The PLAYER executable contains recompiled game code by design; SOURCE contains only port/open-source code.\n'
        + ('Open ArTonelico.exe. Display and language are configured in the in-game PC Settings menu.\n'
           if player else '')
        + ('Russian mode uses text-driven labels and the original artwork for bitmap-only UI.\n'
           if player and 'ru_battle_text' in provenance and 'texture_localization' not in provenance else '')
        + ('PLAYER includes opt-in Russian opening/basic UI packages with source-bound checks and embedded original source bytes; not a full translation.\n'
           if 'ru_player_packages' in provenance else 'No Russian runtime packages are included in this archive.\n')
        + 'SOURCE excludes .at1ru/.at1ui packages, original source catalogs and generated game C++; RU authoring needs your own disc and a separate translation kit.\n'
        'Runtime: exoteric33/ps2-native-recomp; IPU attribution in licenses/runtime.\n'
        + 'TurboKurwaTwinEngine renders with Vulkan through ash and gpu-allocator.\n'
        + 'Bundled dialogue fonts: SIL OFL 1.1, original license/notices at assets/fonts.\n'
        + ('Days One caption font: SIL OFL 1.1, attribution at licenses/Days-One-OFL.txt.\n'
           if 'native_labels_package' in provenance else '')
        + ('Caption rasterizer: stb_truetype, dual-license text at licenses/stb_truetype-LICENSE.txt.\n'
           if 'caption_rasterizer_notice' in provenance else '')
        + 'PLAYER additionally includes SDL2, LLVM/MinGW notices and Vulkan dependency notices under licenses/.\n'
        'Windows system libraries and GPU drivers are OS prerequisites, not compiler/WSL dependencies.\n'
        'Distribute PLAYER together with its matching SOURCE archive; licenses do not grant rights to original game data.\n'
    ).encode())


def prepare(args, archive=None):
    ru_requested = validate_package_options(args)
    payload = Payload(archive)
    runtime = build_helper().source_identity(args.runtime_source, args.runtime_binding)
    native_receipt = contained(args.runtime_build, 'build-receipt.json') if args.player else None
    native = load_json(native_receipt) if args.player else {}
    if args.player and native.get('build_profile') != 'at1-native-pc-v1':
        fail('PLAYER requires the complete native PC build profile')
    if args.player and (native.get('entrypoint') != EMBEDDED_PLAYER_ENTRY
                     or native.get('entrypoint_game_data') != build_helper().EMBEDDED_GAME_DATA):
        fail('PLAYER requires an embedded Windows startup receipt with component data support')
    bound = verified_source_files(runtime)
    provenance = package_provenance(args, runtime, native, bound)
    if args.player:
        if native.get('platform') != 'windows-x64' or native.get('runtime_revision') != runtime['revision'] or native.get('runtime_source') != runtime:
            fail('runtime receipt/source mismatch')
        provenance['entrypoint'] = EMBEDDED_PLAYER_ENTRY
        compilation, provenance['native_compilation'] = native_compilation(args, native, payload)
    add_shared_files(payload, args, provenance, bound)
    if args.player:
        add_player_runtime(payload, args, native, provenance, compilation, bound)
        inputs = launcher_inputs(args.project, native, provenance['canonical_native_sources'])
        provenance['producer_receipts']['runtime'] = binding(native_receipt)
        add_texture_localization(payload, provenance, args, native)
        add_player_data(payload, args, provenance)
        provenance['project_build_inputs'] = inputs
        if ru_requested:
            add_ru_payload(payload, args, provenance)
        dependencies = inventory_dependencies(payload)
    else:
        dependencies = add_source_payload(payload, args, provenance)

    add_distribution_notice(payload, args.player, provenance)
    return payload, {'format': 'artonelico-port-package-v1', 'kind': 'player' if args.player else 'source',
                     'native_only': True,
                     'provenance': provenance, 'dependencies': dependencies, 'files': dict(sorted(payload.inventory.items())),
                     'game_launched': False, 'deck_proton_tested': False}


def archive_slice_adapters(mode, source_pins, tools, resource_inputs):
    """Resolve producer paths against independent source/tool pins, never its own receipt."""
    if mode == 'audio':
        runtime_sources = tuple('upstream/runtime/' + name for name in _NATIVE_SOURCES.AUDIO_RUNTIME_ADAPTERS)
        paths = (*('native/' + name for name in _NATIVE_SOURCES.AUDIO_PROJECT_ADAPTERS), *runtime_sources)
    elif mode == 'resource':
        profile = build_helper().resource_profile()
        paths = (*profile.RESOURCE_PROJECT_ADAPTERS, *profile.RESOURCE_RUNTIME_ADAPTERS, *resource_inputs)
    else:
        fail('unknown native slice: ' + mode)
    return {name: source_pins[name] if name.startswith(('native/', 'upstream/runtime/'))
            else tools[name]['sha256'] for name in paths}


def screen_source_paths(project=PROJECT):
    """Read the final producer's literal inventory without executing its imports."""
    script = contained(project, 'tools/instrument_screen_units.py')
    definitions = [node.value for node in ast.parse(script.read_text()).body
                   if isinstance(node, ast.Assign)
                   and any(isinstance(target, ast.Name) and target.id == 'MODULES' for target in node.targets)]
    if len(definitions) != 1:
        fail('native screen source inventory missing')
    paths = ast.literal_eval(definitions[0])
    if not isinstance(paths, tuple) or not paths or any(
            not isinstance(name, str) or not name.startswith(('tools/', 'native/', 'upstream/runtime/'))
            or '..' in PurePosixPath(name).parts for name in paths):
        fail('native screen source inventory invalid')
    return paths


def verify_native_profile(archive, manifest, names, required, bound, cmake):
    provenance = manifest['provenance']
    if provenance.get('build_profile') != 'at1-native-pc-v1':
        fail('archive requires the complete native PC build profile')
    canonical = provenance.get('canonical_native_sources', {})
    if not isinstance(canonical, dict) or set(canonical) != set(_NATIVE_SOURCES.CANONICAL_SOURCES):
        fail('archive complete native source inventory mismatch')
    for public, value in canonical.items():
        runtime_name = public.removeprefix(_NATIVE_SOURCES.RUNTIME_PREFIX)
        if (not isinstance(value, str) or not SHA.fullmatch(value)
                or (runtime_name != public and bound.get(runtime_name) != value)):
            fail('archive canonical native source binding mismatch: ' + public)
        if manifest['kind'] == 'source':
            required.add(public)
            if public in names and manifest['files'][public]['sha256'] != value:
                fail('archive canonical native source binding mismatch: ' + public)
    builder = build_helper()
    for name in (*builder.FMV_PRODUCER_HEADERS, *_NATIVE_SOURCES.SCENE_CAMERA_HEADERS):
        value = bound.get(name)
        if not isinstance(value, str) or not SHA.fullmatch(value):
            fail('archive producer runtime source binding missing: ' + name)
        if manifest['kind'] == 'source':
            required.add('upstream/runtime/' + name)
    if manifest['kind'] == 'source':
        # Validate authoring inputs with this verifier's trusted implementation;
        # never import or execute the helper bundled inside an untrusted ZIP.
        layout = builder.ui_layout_tools()
        required.update((layout.PROFILE, 'tools/ui_layout.py'))
        if layout.PROFILE in names:
            if not 0 < archive.getinfo(layout.PROFILE).file_size <= layout.MAX_BYTES:
                fail('archive UI layout profile size bound')
            try:
                profile = json.loads(archive.read(layout.PROFILE).decode('utf-8'),
                                     object_pairs_hook=layout.unique)
                expected = layout.render_header(profile).encode('utf-8')
            except (ValueError, UnicodeError, RecursionError) as error:
                fail('archive UI layout profile invalid: ' + str(error))
            for member in layout.HEADERS:
                if member in names and archive.read(member) != expected:
                    fail('archive UI layout generated header mismatch: ' + member)
        if cmake is not None:
            core_member = 'upstream/runtime/' + CORE_AUDIO_CMAKE
            if core_member not in names:
                fail('archive native Core CMake consumer missing')
            core_cmake = archive.read(core_member).decode()
            scene_members = ['upstream/runtime/' + path for path in (CORE_SCENE_CMAKE, ADAPTER_SCENE_CMAKE)]
            if not set(scene_members) <= names:
                fail('archive native scene CMake consumer missing')
            scene = tuple(archive.read(path).decode() for path in scene_members)
            if any(not runtime_cpp_attached(name, cmake.decode(), core_cmake, *scene)
                   for name in _NATIVE_SOURCES.RUNTIME_MODULES if name.endswith('.cpp')):
                fail('archive native CMake consumer missing')
        required.update(native_compiler_tools())
        required.add('tools/instrument_hse_pose.py')
        required.update(screen_source_paths())
        return
    member = 'diagnostics/build/' + COMPILATION_RECEIPT
    selected = provenance.get('native_compilation')
    required.add(member)
    if (not valid_positive_binding(selected) or manifest['files'].get(member) != selected
            or member not in names):
        fail('archive native compilation binding missing or mismatched')
    record = decode_json(archive.read(member), 'native compilation')
    return compilation_tools().validate_compilation_record(
        record, elf_sha=provenance.get('accepted_elf_sha256'))


def verify_texture_labels(archive, manifest, names, required, cmake):
    """Read-only SOURCE/PLAYER contract, including self-consistently rehashed ZIPs."""
    provenance = manifest['provenance']
    canonical = provenance.get('canonical_native_sources', {})
    builder = build_helper()
    asset = provenance.get('native_labels_package')
    rasterizer_notice = provenance.get('caption_rasterizer_notice')
    member = 'diagnostics/build/' + COMPILATION_RECEIPT
    native_payload = {member, TEXTURE_LABEL_PACKAGE, TEXTURE_LABEL_PLAYER_LICENSE, CAPTION_RASTERIZER_NOTICE}
    sources = provenance.get('texture_label_source_files')
    expected_tools = builder.texture_label_tools()
    if not isinstance(sources, dict) or set(sources) != set(expected_tools):
        fail('texture-label source producer inventory missing')
    for name, value in sources.items():
        if not valid_positive_binding(value):
            fail('texture-label source binding malformed: ' + name)
    if manifest['kind'] == 'source':
        required.update(sources)
        if cmake is not None and b'${AT1_NATIVE_SOURCE_DIR}/at1_texture_labels.cpp' not in cmake:
            fail('texture-label SOURCE CMake consumer missing')
        for name, value in sources.items():
            if name in names and manifest['files'][name] != value:
                fail('texture-label SOURCE tool/profile binding mismatch: ' + name)
        if provenance.get('native_compilation') is not None or asset is not None or rasterizer_notice is not None or native_payload & names:
            fail('texture-label runtime payload/producer is PLAYER-only')
        return
    source_sha = canonical[CAPTION_RASTERIZER_HEADER]
    notice_file = manifest['files'].get(CAPTION_RASTERIZER_NOTICE)
    if (not notice_file
            or notice_file.get('sha256') != CAPTION_RASTERIZER_NOTICE_SHA256
            or rasterizer_notice != {'source_sha256': source_sha, 'file': notice_file}):
        fail('stb_truetype license archive source/payload inventory mismatch')
    required.add(CAPTION_RASTERIZER_NOTICE)
    if asset is not None or TEXTURE_LABEL_PACKAGE in names or TEXTURE_LABEL_PLAYER_LICENSE in names:
        ru_names = {name for _, name, *_ in RU_PACKAGES}
        if (not isinstance(asset, dict) or set(asset) != {'format', 'file', 'producer'}
                or asset.get('format') != NATIVE_LABEL_PROVENANCE
                or asset.get('file') != manifest['files'].get(TEXTURE_LABEL_PACKAGE)
                or manifest['files'].get(TEXTURE_LABEL_PLAYER_LICENSE) != sources[TEXTURE_LABEL_FONT_LICENSE]
                or asset.get('producer') != sources[TEXTURE_LABEL_PRODUCER] or not ru_names <= names
                or provenance.get('ru_player_packages') != {n: manifest['files'][n] for n in ru_names}):
            fail('native labels package archive source/payload inventory mismatch')
        required.update((TEXTURE_LABEL_PACKAGE, TEXTURE_LABEL_PLAYER_LICENSE))
        if TEXTURE_LABEL_PACKAGE in names:
            with archive.open(TEXTURE_LABEL_PACKAGE) as stream:
                check_native_labels_prefix(stream.read(8), archive.getinfo(TEXTURE_LABEL_PACKAGE).file_size)


def verify_component_game_data(archive, manifest, record, data_names):
    producers = record.get('producer_sources')
    if (not isinstance(producers, dict) or set(producers) != {*COMPONENT_TOOLS, *COMPONENT_READERS}
            or not all(valid_positive_binding(value) for value in producers.values())):
        fail('component game-data archive producer binding mismatch')
    canonical = manifest['provenance'].get('canonical_native_sources', {})
    for reader in (*COMPONENT_READERS, _NATIVE_SOURCES.PROGRAM_BANK_TOOL, _NATIVE_SOURCES.MEDIA_TOOL):
        if producers[reader]['sha256'] != canonical.get(reader):
            fail('archive canonical native source binding mismatch: ' + reader)

    @contextmanager
    def file(path, expected_size=None):
        member = 'game-data/' + path
        if member not in data_names:
            fail('component game-data archive missing member: ' + member)
        size = archive.getinfo(member).file_size
        if expected_size is not None and size != expected_size:
            fail('component game-data archive member size mismatch: ' + member)
        with archive.open(member) as stream:
            yield stream, size

    def roster(paths, _tree, _retired):
        expected = {'game-data/' + name for name in paths}
        if expected != data_names:
            different = sorted(expected ^ data_names)[:8]
            fail('component game-data archive inventory mismatch: ' + ', '.join(different))

    verified = component_verifier().validate_component_payload(file, roster)
    if verified['elf_sha256'] != manifest['provenance'].get('accepted_elf_sha256'):
        fail('game-data archive boot ELF/runtime mismatch')
    if verified['logical_bytes'] != record['logical_bytes']:
        fail('component game-data layout identity/geometry mismatch')
    for row in verified['files']:
        name = 'game-data/' + row['path']
        if record['files'][name] != {'size': row['size'], 'sha256': row['sha256']}:
            fail('archive content hash mismatch: ' + name)


def read_package_manifest(archive):
    names, folded = set(), set()
    for info in archive.infolist():
        safe_name(info.filename)
        if info.is_dir() or stat.S_ISLNK(info.external_attr >> 16) or info.filename.casefold() in folded:
            fail('unsafe/duplicate archive member: ' + info.filename)
        names.add(info.filename)
        folded.add(info.filename.casefold())
    manifest = json.loads(archive.read('package-manifest.json'))
    if manifest.get('format') != 'artonelico-port-package-v1' or manifest.get('kind') not in {'player', 'source'}:
        fail('invalid package manifest')
    provenance = manifest['provenance']
    if 'bundled_art' in provenance or any(n == 'hd-art' or n.startswith('hd-art/') for n in folded):
        fail('retired bundled HD-Art archive content')
    kind = manifest['kind']
    game_record = provenance.get('game_data')
    component_data = isinstance(game_record, dict) and game_record.get('format') == COMPONENT_FORMAT
    if 'native_game_data' in provenance or ('game_data' in provenance and not component_data):
        fail('retired game-data archive format; expected AT1LAY01 component data')
    if kind == 'source' and (RU_BATTLE_TEXT in names or 'ru_battle_text' in provenance):
        fail('RU battle text is PLAYER-only')
    if kind == 'player' and any(PurePosixPath(name).suffix.casefold() in RETIRED_DISC_SUFFIXES for name in names):
        fail('retired PAK/ISO archive member; import with build_component_data.py')
    # The component verifier owns every path inside game-data, including
    # source-named RPK members. Program data cannot travel outside that tree.
    if kind == 'player' and any(not name.startswith('game-data/') and
                                (name.endswith('.elf') or PurePosixPath(name).suffix in PROGRAM_SUFFIXES)
                                for name in folded):
        fail('unexpected program archive member outside game-data')
    cfg = configparser.ConfigParser(interpolation=None, strict=True)
    try:
        cfg.read_string(archive.read('config/launcher-defaults.ini').decode('utf-8-sig'))
        launcher = cfg['launcher']
    except (configparser.Error, UnicodeError, KeyError) as error:
        raise ValueError('invalid archive launcher defaults') from error
    if 'iso' in launcher or 'iso' in provenance.get('personalized_ini_keys', []):
        fail('retired ISO archive launcher defaults; use imported component data')
    if any(launcher.get(key, '') for key in ('text_edits', 'battle_text')):
        fail('archive launcher defaults must keep text_edits and battle_text empty')
    if 'game_data' in launcher:
        fail('retired game_data archive launcher override; use launcher --game-data DIR')
    if manifest.get('native_only') is not True:
        fail('retired mixed-renderer archive; expected the native PC package')
    if any(name.startswith(('gs/', 'upstream/gs/', 'licenses/gs/')) for name in folded):
        fail('native-only archive contains external GS payload')
    if ('gs_source' in provenance or 'gs_binding' in provenance or
            'gs' in provenance.get('producer_receipts', {})):
        fail('native-only archive contains external GS provenance')
    if any(key in launcher for key in ('renderer', 'scale')):
        fail('retired renderer/GS scale settings in native PC package')
    if set(manifest['files']) | {'package-manifest.json'} != names:
        fail('archive membership mismatch')
    return manifest, names, folded


class _ArchiveVerifier:
    """One read-only view of a package and its required member inventory."""

    def __init__(self, archive):
        self.archive = archive
        self.manifest, self.names, self.folded = read_package_manifest(archive)
        self.files = self.manifest['files']
        self.kind = self.manifest['kind']
        self.provenance = self.manifest['provenance']
        self.bound = verified_source_files(self.provenance['runtime_source'])
        self.startup_sources = self.provenance.get('project_build_inputs', {}).get('launcher_sources', {})
        self.required = {*READER_FILES, *SETTINGS_DOCS, *JAPANESE_PACK, 'NOTICES.md', 'licenses/runtime/LICENSE'}

    def verify(self):
        self.verify_runtime()
        checked = self.verify_game_data()
        self.verify_fonts()
        cmake_path = 'upstream/runtime/CMakeLists.txt'
        cmake = self.archive.read(cmake_path) if self.kind == 'source' and cmake_path in self.names else None
        compilation = verify_native_profile(self.archive, self.manifest, self.names, self.required, self.bound, cmake)
        checked.update(self.verify_texture_localization())
        self.verify_settings_and_cursors()
        if self.kind == 'player':
            self.verify_player()
        else:
            self.verify_source()
        self.verify_ui_profile()
        self.verify_resource_profile(cmake)
        if self.kind == 'player':
            verify_compilation_semantics(compilation, self.provenance, self.bound)
        verify_texture_labels(self.archive, self.manifest, self.names, self.required, cmake)
        self.verify_renderer()
        self.verify_contents(checked)

    def verify_runtime(self):
        # Complete vendored identities bind ordinary sources too, not only
        # the native modules with feature-specific gates below. Rewriting a
        # ZIP's member hashes must not detach it from the reviewed inventory.
        if self.kind == 'source':
            prefix = 'upstream/runtime/'
            expected = {prefix + name: value for name, value in self.bound.items()
                        if included_upstream_source(name)}
            actual = {name for name in self.names if name.startswith(prefix)}
            if actual != set(expected):
                different = sorted(actual.symmetric_difference(expected))
                fail('archive complete runtime source inventory mismatch: ' + ', '.join(different[:8]))
            changed = [name for name, value in expected.items() if self.files[name].get('sha256') != value]
            if changed:
                fail('archive complete runtime source binding mismatch: ' + ', '.join(sorted(changed)[:8]))
        if self.kind == 'player':
            if (self.provenance.get('entrypoint') != EMBEDDED_PLAYER_ENTRY
                    or set(self.provenance.get('producer_receipts', {})) != {'runtime'}
                    or not valid_positive_binding(self.provenance['producer_receipts']['runtime'])
                    or self.provenance.get('accepted_elf_sha256') != RESOURCE_ELF_SHA
                    or not isinstance(self.startup_sources, dict) or not EMBEDDED_ENTRY_SOURCES <= set(self.startup_sources)
                    or any(self.startup_sources[name] != self.provenance.get('canonical_native_sources', {}).get(name)
                           for name in (PROGRAM_READER, _NATIVE_SOURCES.PROGRAM_BANK_READER))
                    or any(not isinstance(sha, str) or not SHA.fullmatch(sha) for sha in self.startup_sources.values())
                    or any(self.startup_sources.get('upstream/runtime/' + name) != self.bound.get(name)
                           for name in (ASSET_INPUT, 'core/runtime/src/render/gpu/at1_dds.hpp', 'core/runtime/src/render/gpu/at1_dds_file.hpp'))
                    or {name for name in self.names if Path(name).suffix.casefold() == '.exe'} != {'ArTonelico.exe'}):
                fail('embedded Windows startup archive inventory mismatch')

    def verify_game_data(self) -> set[str]:
        # Only component members are streamed and verified here. Loose files and
        # native fonts still go through the ordinary content check.
        game_record = self.provenance.get('game_data')
        component_data = game_record is not None
        if component_data and 'game-data' in self.folded:
            fail('component game-data archive root is not a directory')
        data_names = {n for n in self.names if n.casefold().startswith('game-data/')}
        if self.kind == 'source':
            data_names.difference_update(SOURCE_AGENT_DOCS)
        loose_names = {n for n in data_names if n.startswith(LOOSE_PREFIX)}
        if loose_names or 'loose_resources' in self.provenance:
            if (not component_data or self.kind != 'player' or 'native_compilation' not in self.provenance
                    or self.provenance.get('accepted_elf_sha256') != RESOURCE_ELF_SHA
                    or self.provenance.get('loose_resources') != loose_inventory(self.files)):
                fail('loose resources require a retail component PLAYER and exact source inventory')
            data_names -= loose_names
        self.verify_native_resources()
        data_names.discard(NATIVE_FONT_BLOB)
        if game_record is not None or data_names:
            if (self.kind != 'player' or not isinstance(game_record, dict)
                    or set(game_record) != {'format', 'logical_bytes', 'files', 'producer_sources'}
                    or type(game_record.get('logical_bytes')) is not int
                    or not 0 < game_record['logical_bytes'] <= COMPONENT_MAX_LOGICAL or game_record['logical_bytes'] % 2048
                    or not all('game-data/' + path in data_names for path in COMPONENT_BOOT_FILES)
                    or not isinstance(game_record.get('files'), dict) or set(game_record['files']) != data_names):
                fail('game-data archive inventory mismatch')
            for name in data_names:
                if (not valid_positive_binding(game_record['files'][name])
                        or game_record['files'][name] != self.files[name]):
                    fail('game-data archive source binding mismatch: ' + name)
            verify_component_game_data(self.archive, self.manifest, game_record, data_names)
        return data_names

    def verify_native_resources(self):
        resource = self.provenance.get('native_resources')
        directory_names = {n for n in self.names if n.startswith(NATIVE_FONT_BLOB + '/')}
        if resource is not None or NATIVE_FONT_BLOB in self.names or directory_names:
            selected = self.provenance.get('resource_manifest', {}).get('package', {})
            selected_blob = {'size': selected.get('blob_bytes'), 'sha256': selected.get('blob_sha256')}
            expected_fields = {'format', 'elf_sha256', 'blob', 'producer'}
            if (self.kind != 'player' or not isinstance(resource, dict)
                    or set(resource) != expected_fields
                    or resource.get('format') != 'at1-native-resources-v1'
                    or resource.get('elf_sha256') != selected.get('elf_sha256')
                    or self.provenance.get('accepted_elf_sha256') != selected.get('elf_sha256')
                    or resource.get('blob') != selected_blob
                    or directory_names or self.files.get(NATIVE_FONT_BLOB) != selected_blob
                    or resource.get('producer') != self.provenance.get('native_slice_tools', {}).get(resource_producer_tool(selected))
                    or 'native_compilation' not in self.provenance):
                fail('native resource archive binding/inventory mismatch')

    def verify_fonts(self):
        font_tools = build_helper().font_profile_tools()
        if (font_tools.CATALOG not in self.names or self.archive.getinfo(font_tools.CATALOG).file_size > font_tools.MAX_BYTES):
            fail('missing or oversized font profile catalog')
        font_members = font_tools.members(self.archive.read(font_tools.CATALOG))
        self.required.update(font_members)
        present_fonts = {n: self.files[n] for n in self.names if n.startswith('assets/fonts/')}
        if set(font_members) != set(present_fonts) or any(
                pin is not None and present_fonts[name].get('sha256') != pin for name, pin in font_members.items()):
            fail('font payload archive inventory/content mismatch')
        font_reader_sha = self.provenance.get('canonical_native_sources', {}).get(font_tools.READER)
        if not font_reader_sha or self.provenance.get('font_assets') != present_fonts:
            fail('font profile archive binding mismatch')
        if self.kind == 'source':
            self.required.add(font_tools.TOOL)
        elif self.startup_sources.get(font_tools.READER) != font_reader_sha or font_tools.TOOL not in self.startup_sources:
            fail('font profile archive launcher source binding mismatch')

    def verify_texture_localization(self) -> set[str]:
        localized = self.provenance.get('texture_localization')
        locale_names = {n for n in self.names if n == TEXTURE_LOCALE_MANIFEST
                        or n.startswith('localization/ru-opening/textures/')}
        if any(PurePosixPath(n).suffix.casefold() == '.dds' for n in self.names - locale_names):
            fail('archive DDS must be in the verified Russian texture localization')
        if localized is None and not locale_names:
            return set()
        if (self.kind != 'player' or not isinstance(localized, dict)
                or set(localized) != {'format', 'locale', 'elf_sha256', 'files', 'coverage_verified'}
                or localized.get('format') != 'at1-texture-localization-v2' or localized.get('locale') != 'ru'
                or localized.get('elf_sha256') != RESOURCE_ELF_SHA or localized.get('coverage_verified') is not False
                or self.provenance.get('accepted_elf_sha256') != RESOURCE_ELF_SHA
                or 'native_hd' not in self.provenance or TEXTURE_LOCALE_MANIFEST not in self.names):
            fail('texture localization archive provenance/inventory missing')
        if self.archive.getinfo(TEXTURE_LOCALE_MANIFEST).file_size > 8 << 20:
            fail('texture localization manifest size bound')
        doc = texture_locale_manifest(self.archive.read(TEXTURE_LOCALE_MANIFEST))
        if ASSET_INPUT not in self.bound:
            fail('localized texture bank requires the range reader')
        expected = {TEXTURE_LOCALE_MANIFEST, TEXTURE_LOCALE_BANK}
        if locale_names != expected or localized['files'] != {n: self.files[n] for n in locale_names}:
            fail('texture localization archive required payload mismatch')
        rows = sorted(doc['textures'], key=lambda row: row['key'])
        directory = texture_bank_directory(rows)
        size = len(directory) + sum(row['size'] for row in rows)
        if self.archive.getinfo(TEXTURE_LOCALE_BANK).file_size != size:
            fail('localized texture bank extent')
        with self.archive.open(TEXTURE_LOCALE_BANK) as source:
            if source.read(len(directory)) != directory:
                fail('localized texture bank directory mismatch')
            bank_hash = hashlib.sha256(directory)
            for row in rows:
                stream_texture_member(row, source, bank_hash)
        if self.files[TEXTURE_LOCALE_BANK] != {'size': size, 'sha256': bank_hash.hexdigest()}:
            fail('archive content hash mismatch: ' + TEXTURE_LOCALE_BANK)
        return {TEXTURE_LOCALE_BANK}

    def verify_settings_and_cursors(self):
        if 'frontend_sources' in self.provenance or any(name in self.names for name in
                ('native/at1_launcher_frontend.hpp', 'native/at1_launcher_frontend.cpp', 'ArTonelicoLauncher.exe')):
            fail('retired sidecar frontend in native PC package')
        canonical_settings = self.provenance.get('canonical_native_sources', {}).get('native/at1_player_settings.hpp')
        if 'host/at1_player_settings.hpp' in self.bound or not {'host/settings.hpp', 'host/quickmenu.hpp'} <= self.bound.keys():
            fail('in-game settings canonical/runtime inventory mismatch')
        if self.kind == 'source':
            self.required.update(('upstream/runtime/host/settings.hpp', 'upstream/runtime/host/quickmenu.hpp'))
        elif self.startup_sources.get('native/at1_player_settings.hpp') != canonical_settings:
            fail('in-game settings launcher producer inventory mismatch')
        cursors = self.provenance.get('cursor_assets')
        if 'host/at1_cursor.hpp' in self.bound or cursors is not None:
            if not isinstance(cursors, dict) or set(cursors) != set(CURSOR_FILES):
                fail('cursor archive inventory mismatch')
            if any(not valid_positive_binding(value) for value in cursors.values()):
                fail('invalid cursor source binding')
            if 'cmake/embed-cursors.cmake' not in self.bound:
                fail('native cursor source requires the embedded cursor producer')
            if self.kind == 'source':
                self.required.update((*CURSOR_FILES, 'assets/cursors/at1-crystal.svg', 'tools/build_input_cursor.py'))
                for name in CURSOR_FILES:
                    if name in self.names and self.files[name] != cursors[name]:
                        fail('cursor archive source binding mismatch: ' + name)
            elif any(name.startswith('assets/cursors/') for name in self.names):
                fail('embedded cursor PLAYER must not contain loose cursor assets')

    def verify_player(self):
        self.required |= {*RUNTIME_FILES, 'licenses/vulkan/LICENSE.MIT', 'licenses/vulkan/LICENSE.APACHE', 'licenses/vulkan/NOTICE'}
        ru_names = {name for _, name, *_ in RU_PACKAGES}
        ru_record = self.provenance.get('ru_player_packages')
        if ru_record is not None and (not isinstance(ru_record, dict) or set(ru_record) != ru_names):
            fail('invalid RU PLAYER package inventory')
        if ru_names & self.names or ru_record is not None:
            if not ru_names <= self.names:
                fail('paired RU PLAYER packages missing')
            for _, name, magic, limit in RU_PACKAGES:
                if ru_record is not None and ru_record[name] != self.files[name]:
                    fail('RU PLAYER package binding mismatch: ' + name)
                if not len(magic) <= self.archive.getinfo(name).file_size <= limit:
                    fail('RU package size bound: ' + name)
                with self.archive.open(name) as stream:
                    if stream.read(len(magic)) != magic:
                        fail('RU package magic mismatch: ' + name)
        edits = self.provenance.get('ru_opening_edits')
        if edits is not None or RU_OPENING_EDITS in self.names:
            if (not ru_names <= self.names or RU_OPENING_EDITS not in self.names
                    or edits is None or edits != self.files.get(RU_OPENING_EDITS)):
                fail('RU opening edits binding or baseline package missing')
            self.required.add(RU_OPENING_EDITS_DOC)
            with self.archive.open(RU_OPENING_EDITS) as stream:
                validate_ru_opening_edits(stream.read(RU_OPENING_EDITS_LIMIT + 1),
                                          self.files[RU_PACKAGES[0][1]]['sha256'])
        battle = self.provenance.get('ru_battle_text')
        if battle is not None or RU_BATTLE_TEXT in self.names:
            parser_sha = self.provenance.get('canonical_native_sources', {}).get(RU_BATTLE_TEXT_HEADER)
            if (not {RU_BATTLE_TEXT, TEXTURE_LABEL_PACKAGE, *ru_names} <= self.names
                    or battle is None or battle != self.files.get(RU_BATTLE_TEXT)
                    or not isinstance(parser_sha, str) or not SHA.fullmatch(parser_sha)
                    or self.startup_sources.get(RU_BATTLE_TEXT_HEADER) != parser_sha):
                fail('RU battle text is missing its runtime/launcher parser or caption package binding')
            self.required.add(RU_BATTLE_TEXT_DOC)
            with self.archive.open(RU_BATTLE_TEXT) as stream:
                validate_ru_battle_text(stream.read(RU_BATTLE_TEXT_LIMIT + 1))
        if not set(COMPONENT_CONSUMERS) <= self.bound.keys():
            fail('archive component game data runtime consumer binding mismatch')

    def verify_source(self):
        self.required |= {'SOURCE-BUILD.md', 'tools/package_port.py', 'upstream/runtime/CMakeLists.txt', *SOURCE_AGENT_DOCS}
        self.required.update(('tools/native_sources.py', 'tools/windows_toolchain.py'))
        authored_catalogs = {PC_SETTINGS_TEXT_SAMPLE, *CAMPAIGN_TARGETS, *JAPANESE_PACK}
        authored_catalogs.update(n for n in build_helper().texture_label_tools() if n.startswith('localization/'))
        campaign = campaign_source_files(self.names.__contains__, self.archive.read)
        self.required.update(campaign)
        if any(non_source_member(n) or (n.casefold().startswith('localization/') and Path(n).suffix != '.md'
                                        and n not in authored_catalogs) for n in self.names):
            fail('non-source archive member')
        self.required.update(('tools/native_input_plan.py', *COMPONENT_TOOLS))
        for name in COMPONENT_CONSUMERS:
            member = 'upstream/runtime/' + name
            self.required.add(member)
            if member in self.names and self.files[member]['sha256'] != self.bound.get(name):
                fail('archive component game-data runtime consumer binding mismatch: ' + name)
        tools = self.provenance.get('component_data_tools')
        if not isinstance(tools, dict) or set(tools) != set(COMPONENT_TOOLS):
            fail('archive component game-data tool inventory mismatch')
        for name, expected in tools.items():
            if not valid_positive_binding(expected) or (name in self.names and self.files[name] != expected):
                fail('archive component game-data tool binding mismatch: ' + name)

    def verify_ui_profile(self):
        ui_profile = self.provenance.get('ui_source_profile')
        builder = build_helper()
        expected_paths = {builder.UI_PROFILE_SOURCE, builder.UI_PROFILE_VALIDATOR}
        if (
            not isinstance(ui_profile, dict)
            or set(ui_profile) != {'profile', 'sources'}
            or not isinstance(ui_profile['sources'], dict)
            or set(ui_profile['sources']) != expected_paths
        ):
            fail('UI source profile archive inventory mismatch')
        profile = ui_profile['profile']
        for name, value in ui_profile['sources'].items():
            if not valid_positive_binding(value):
                fail('UI source profile archive source binding malformed: ' + name)
        if (
            not isinstance(profile, dict)
            or set(profile) != {'id', 'sha256', 'path', 'validator_sha256'}
            or profile['path'] != builder.UI_PROFILE_SOURCE
            or ui_profile['sources'][builder.UI_PROFILE_SOURCE].get('sha256') != profile['sha256']
            or ui_profile['sources'][builder.UI_PROFILE_VALIDATOR].get('sha256') != profile['validator_sha256']
        ):
            fail('UI source profile archive binding mismatch')
        if self.kind == 'source':
            self.required.update((*expected_paths, 'tools/native_ui_plan.py'))
            for name, value in ui_profile['sources'].items():
                if name in self.names and self.files[name] != value:
                    fail('UI source profile SOURCE binding mismatch: ' + name)
            if profile['path'] in self.names:
                if self.archive.getinfo(profile['path']).file_size > 128 * 1024:
                    fail('UI source profile archive size bound')
                parsed = builder.ui_profile_validator().parse_profile(self.archive.read(profile['path']))
                if parsed.name != profile['id'] or parsed.profile_sha256 != profile['sha256']:
                    fail('UI source profile SOURCE identity mismatch')

    def verify_resource_profile(self, cmake):
        canonical = self.provenance.get('canonical_native_sources', {})
        tools = self.provenance.get('native_slice_tools')
        resource_manifest = self.provenance.get('resource_manifest')
        if (
            not isinstance(resource_manifest, dict)
            or set(resource_manifest) != {'format', 'profile', 'package', 'sources'}
            or resource_manifest['format'] != 'at1-resource-manifest-v1'
        ):
            fail('native resource manifest inventory missing')
        resource_helper = build_helper().resource_profile()
        header = resource_helper.manifest_header(
            resource_manifest['package'], resource_manifest['profile']
        ).encode()
        pins = resource_manifest['sources']
        selected = (RESOURCE_SELECTION,) if isinstance(pins, dict) and RESOURCE_SELECTION in pins else ()
        pin_names = {
            'native/at1_resource_manifest.hpp',
            'tools/resource_profile.py',
            'config/native-resource-profile.json',
            *selected,
        }
        if (
            not isinstance(pins, dict)
            or set(pins) != pin_names
            or any(not isinstance(h, str) or not SHA.fullmatch(h) for h in pins.values())
            or hashlib.sha256(header).hexdigest() != pins['native/at1_resource_manifest.hpp']
            or canonical.get('native/at1_resource_manifest.hpp') != pins['native/at1_resource_manifest.hpp']
        ):
            fail('native resource generated manifest binding mismatch')
        if not selected and resource_manifest['package'] != resource_manifest['profile']['default_package']:
            fail('native resource package has no reviewed selection receipt')
        if (
            selected
            and resource_manifest['package'].get('resource_profile_sha256')
            != pins['config/native-resource-profile.json']
        ):
            fail('native resource selected profile binding mismatch')
        tool_inventory = slice_tool_inventory(resource_helper, resource_manifest['package'], selected)
        if not isinstance(tools, dict) or set(tools) != tool_inventory:
            fail('native slice tool inventory missing')
        for name, b in tools.items():
            if not valid_positive_binding(b):
                fail('native slice tool binding missing: ' + name)
        for name in ('tools/resource_profile.py', 'config/native-resource-profile.json', *selected):
            if tools[name]['sha256'] != pins[name]:
                fail('native resource profile/tool inventory mismatch: ' + name)
        # The complete native profile above authenticates every slice owner,
        # including direct project TUs and retained header mirrors.
        if any(not isinstance(self.bound.get(n), str) or not SHA.fullmatch(self.bound[n]) for n in ADX_SOURCES):
            fail('native ADX decoder source inventory missing')
        self.required.add(FLAC_NOTICE)
        if FLAC_NOTICE in self.names and self.files[FLAC_NOTICE]['sha256'] != self.bound['core/' + FLAC_NOTICE]:
            fail('native FLAC license binding mismatch')
        if self.kind == 'source':
            self.required.update(
                (
                    *tool_inventory,
                    *selected,
                    *('upstream/runtime/' + n for n in ADX_SOURCES),
                    'upstream/runtime/host/main.cpp',
                    'upstream/runtime/core/host/music_capture_file.hpp',
                    'upstream/runtime/runtime/src/system.cpp',
                )
            )
            for name, b in tools.items():
                if name in self.names and self.files[name] != b:
                    fail('native slice SOURCE tool binding mismatch: ' + name)
            if (
                'config/native-resource-profile.json' in self.names
                and json.loads(self.archive.read('config/native-resource-profile.json'))
                != resource_manifest['profile']
            ):
                fail('native resource SOURCE profile content mismatch')
            if (
                selected
                and RESOURCE_SELECTION in self.names
                and json.loads(self.archive.read(RESOURCE_SELECTION)) != resource_manifest['package']
            ):
                fail('native resource SOURCE package selection mismatch')
            for name in ADX_SOURCES:
                member = 'upstream/runtime/' + name
                if member in self.names and self.files[member]['sha256'] != self.bound[name]:
                    fail('native ADX SOURCE binding mismatch')
            core_member = 'upstream/runtime/' + CORE_AUDIO_CMAKE
            if cmake is not None:
                if core_member not in self.names:
                    fail('native slice Core CMake consumer missing')
                core_cmake = self.archive.read(core_member).decode()
                if any(not runtime_cpp_attached(n, cmake.decode(), core_cmake)
                       for n in ADX_SOURCES if n.endswith('.cpp')):
                    fail('native slice CMake consumer missing')

    def verify_renderer(self):
        canonical = self.provenance['canonical_native_sources']
        if self.kind == 'player' and self.provenance.get('native_hd') != native_hd_receipt(canonical):
            fail('archive native HD producer/source mismatch')
        notice = 'licenses/runtime/xxhash-LICENSE.txt'
        self.required.add(notice)
        content = self.archive.read(notice) if notice in self.names else None
        if self.kind == 'source':
            registry = 'upstream/runtime/core/engine/vulkan/build.rs'
            self.required.add(registry)
            if registry in self.names and b'raster_color.frag' not in self.archive.read(registry):
                fail('archive native raster shader registry missing')
            header = 'upstream/runtime/core/runtime/src/render/gpu/at1_hd_xxhash.h'
            if content is not None and header in self.names:
                data = self.archive.read(header)
                end = data.find(b'*/')
                if end < 0 or content != data[:end + 2] + b'\n':
                    fail('archive xxHash notice/source mismatch')
        if content is not None:
            if not all(value in content for value in (b'xxHash', b'BSD 2-Clause License', b'Copyright', b'AS IS')):
                fail('archive xxHash BSD notice missing or incomplete')

    def verify_contents(self, checked: set[str]):
        if not self.required <= self.names:
            fail('required archive inventory missing: ' + ', '.join(sorted(self.required - self.names)))
        # Only skip members whose bytes and binding were checked by their reader.
        for name, expected in self.files.items():
            if name in checked:
                continue
            h = hashlib.sha256()
            with self.archive.open(name) as stream:
                for chunk in iter(lambda: stream.read(4 << 20), b''):
                    h.update(chunk)
            if {'size': self.archive.getinfo(name).file_size, 'sha256': h.hexdigest()} != expected:
                fail('archive content hash mismatch: ' + name)


def verify_archive(path: Path) -> dict:
    with zipfile.ZipFile(path) as archive:
        verifier = _ArchiveVerifier(archive)
        verifier.verify()
    return {'kind': verifier.kind, 'files': len(verifier.names), 'sha256': digest(path), 'size': path.stat().st_size,
            'membership_crc_sha256_verified': True, 'provenance': verifier.provenance}


def _rename_zip_exclusive(source: Path, destination: Path) -> None:
    if os.name == 'nt':
        # Unlike POSIX rename, Windows os.rename refuses an existing target.
        os.rename(source, destination)
        return
    if sys.platform.startswith('linux'):
        import ctypes
        rename = getattr(ctypes.CDLL(None, use_errno=True), 'renameat2', None)
        if rename is not None:
            rename.argtypes = (ctypes.c_int, ctypes.c_char_p, ctypes.c_int, ctypes.c_char_p, ctypes.c_uint)
            rename.restype = ctypes.c_int
            if not rename(-100, os.fsencode(source), -100, os.fsencode(destination), 1):  # AT_FDCWD, RENAME_NOREPLACE
                return
            error = ctypes.get_errno()
            raise OSError(error, os.strerror(error), str(destination))
    fail('destination volume has no exclusive ZIP publication operation')


def _zip_work_dir(scratch: Path, destination: Path) -> Path:
    return scratch if scratch.stat().st_dev == destination.parent.stat().st_dev else destination.parent


def package_member_info(name, value=None):
    info = zipfile.ZipInfo(name, date_time=(2020, 1, 1, 0, 0, 0))
    info.compress_type = zipfile.ZIP_DEFLATED
    if name.startswith('game-data/') and name != 'game-data/fonts.at1res':
        # Encoded game archives/video dominate this large payload.
        info._compresslevel = 1
    mode = 0o755 if isinstance(value, Path) and value.stat().st_mode & 0o111 else 0o644
    info.external_attr = (stat.S_IFREG | mode) << 16
    return info


def export(args) -> dict:
    destination = args.destination.absolute()
    if destination.exists() or destination.is_symlink():
        fail('refusing to overwrite destination: ' + str(destination))
    if destination.suffix.lower() != '.zip' or not destination.parent.is_dir():
        fail('destination must be a new .zip in an existing directory')
    for root in (args.project, args.runtime_source, args.runtime_build,
                 getattr(args, 'game_data', None),
                 getattr(args, 'native_resources', None), getattr(args, 'texture_localization', None),
                 getattr(args, 'loose_resources', None),
                 args.vulkan_notices, args.sdl_root, args.mingw_root):
        if root is not None and destination.resolve().is_relative_to(root.resolve()):
            fail('destination must be outside input trees')
    if args.check:
        payload, manifest = prepare(args)
        return {'status': 'checked-only', 'kind': manifest['kind'], 'files': len(payload.files) + 1,
                'manifest_sha256': hashlib.sha256(json.dumps(manifest, sort_keys=True).encode()).hexdigest(),
                'dependencies': manifest['dependencies'], 'provenance': manifest['provenance'], 'archive_created': False}
    if not os.environ.get('AGENT_OUT_DIR') or not os.environ.get('AGENT_RUN_DIR'):
        fail('set AGENT_OUT_DIR and AGENT_RUN_DIR to fresh work directories before export')
    # Publish the verified archive itself. When the output is on another
    # volume, the hidden staging file belongs to that explicit output folder.
    work_dir = _zip_work_dir(Path(os.environ['AGENT_OUT_DIR']), destination)
    temporary = None
    original = None
    created = False
    try:
        with tempfile.NamedTemporaryFile(dir=work_dir, prefix='.at1-publish-', suffix='.zip', delete=False) as stream:
            temporary = Path(stream.name)
        with zipfile.ZipFile(temporary, 'w', compression=zipfile.ZIP_DEFLATED, compresslevel=6, allowZip64=True) as archive:
            payload, manifest = prepare(args, archive)
            for name, value in sorted(payload.files.items()):
                if isinstance(value, TextureBank):
                    continue  # already emitted and hashed by its producer
                info = package_member_info(name, value)
                with archive.open(info, 'w', force_zip64=True) as output:
                    if isinstance(value, Path):
                        with value.open('rb') as source:
                            shutil.copyfileobj(source, output, 4 << 20)
                    else:
                        output.write(value)
            archive.writestr('package-manifest.json', json.dumps(manifest, ensure_ascii=False, sort_keys=True, indent=2) + '\n')
        verified = verify_archive(temporary)
        # Re-discover names and re-hash all sources/receipts after ZIP generation.
        if prepare(args)[1] != manifest:
            fail('source/payload/receipt changed during export')
        with temporary.open('r+b') as stream:
            os.fsync(stream.fileno())
        original = temporary.stat(follow_symlinks=False)
        try:
            os.link(temporary, destination)
        except OSError as error:
            if error.errno not in (errno.EXDEV, errno.EOPNOTSUPP, errno.ENOSYS, errno.EPERM) and getattr(error,'winerror',None) not in (1, 17, 50):
                raise
            _rename_zip_exclusive(temporary, destination)
            created = True
            temporary = None
            publication = 'exclusive-rename'
        else:
            created = True
            publication = 'same-inode'
        published = destination.stat(follow_symlinks=False)
        if (not stat.S_ISREG(published.st_mode) or not os.path.samestat(original,published) or
                published.st_size != verified['size'] or published.st_mtime_ns != original.st_mtime_ns):
            fail('published archive identity mismatch')
        return {'status': 'exported', 'archive': str(destination), **verified,
                'publication': publication,
                'game_launched': False, 'deck_proton_tested': False}
    except BaseException:
        if created and original is not None:
            try:
                if os.path.samestat(original, destination.stat(follow_symlinks=False)):
                    destination.unlink()
            except FileNotFoundError:
                pass
        raise
    finally:
        if temporary is not None:
            temporary.unlink(missing_ok=True)


def parser():
    p = argparse.ArgumentParser(description=__doc__)
    mode = p.add_mutually_exclusive_group(required=True)
    mode.add_argument('--player', action='store_true', help='standalone Windows player ZIP')
    mode.add_argument('--source-only', action='store_true', help='public source ZIP, no game code/data')
    mode.add_argument('--verify', type=Path, metavar='ZIP', help='verify an existing ZIP without extracting or launching it')
    p.add_argument('--project', type=Path, default=PROJECT)
    p.add_argument('--runtime-source', type=Path)
    p.add_argument('--runtime-binding', type=Path)
    p.add_argument('--runtime-build', type=Path)
    p.add_argument('--mingw-root', type=Path, help='existing llvm-mingw distribution root, for license texts only')
    p.add_argument('--sdl-root', type=Path, help='existing SDL2 devel root, for SDL.h license only')
    p.add_argument('--vulkan-notices', type=Path, help='reviewed LICENSE.MIT, LICENSE.APACHE, NOTICE plus third-party notices')
    p.add_argument('--game-data', type=Path,
                   help='native PLAYER only: bundle a validated disc.at1layout tree; retail RPK and music ship as named files')
    p.add_argument('--loose-resources', type=Path, help='PLAYER: directory produced by export_loose_resources.py from the retail title/battle roots')
    p.add_argument('--native-resources', type=Path, help='optional imported fonts.at1res directory, separately bound native-resource asset; PLAYER only')
    p.add_argument('--texture-localization', type=Path, help='optional native RU texture-localization.json + textures/*.dds; PLAYER only, not coverage certification')
    p.add_argument('--textures', help='PLAYER only: texture path in archived INI; NEVER reads/copies the pack')
    p.add_argument('--ru-opening-package', type=Path, help='PLAYER only: explicit AT1RU04 package; requires --ru-ui-package')
    p.add_argument('--ru-ui-package', type=Path, help='PLAYER only: explicit AT1UI01 package; requires --ru-opening-package')
    p.add_argument('--ru-opening-edits', type=Path, help='PLAYER only: UTF-8 AT1TEXT1 editable replacements bound to --ru-opening-package')
    p.add_argument('--ru-battle-text', type=Path, help='native PLAYER: editable AT1BATTLE1 text, requires --native-labels-package and both RU packages')
    p.add_argument('--native-labels-package', type=Path,
                   help='optional AT1LBL3 caption catalog with embedded TTF, PLAYER with both RU packages and the complete native compilation')
    p.add_argument('--destination', type=Path, help='new ZIP outside all input directories; parent must exist')
    p.add_argument('--check', action='store_true', help='preflight all bindings/dependencies; no files written')
    return p


def main(argv=None) -> int:
    p = parser()
    args = p.parse_args(argv)
    try:
        if not args.player and (args.textures is not None or args.game_data is not None):
            fail('--textures/--game-data are PLAYER-only, never SOURCE customization')
        validate_ru_options(args)
        if args.verify:
            result = verify_archive(args.verify)
        else:
            required = ['runtime_source', 'destination']
            if args.player:
                required += ['runtime_build', 'mingw_root', 'sdl_root', 'vulkan_notices']
            for key in required:
                if getattr(args, key) is None:
                    fail('required --' + key.replace('_', '-'))
            args.project = args.project.resolve(strict=True)
            for key in required:
                if key != 'destination':
                    path = getattr(args, key)
                    if path.is_symlink() or not path.is_dir():
                        fail('real input directory required: ' + str(path))
                    setattr(args, key, path.resolve(strict=True))
            result = export(args)
        print(json.dumps(result, ensure_ascii=False, sort_keys=True))
        return 0
    except (OSError, ValueError, KeyError, TypeError, subprocess.CalledProcessError, zipfile.BadZipFile) as error:
        print(json.dumps({'status': 'refused', 'error': str(error), 'archive_created': False}, ensure_ascii=False))
        return 2


if __name__ == '__main__':
    raise SystemExit(main())








