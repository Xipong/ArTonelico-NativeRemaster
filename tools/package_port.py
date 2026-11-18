#!/usr/bin/env python3
"""Export a receipt-bound player or source ZIP; never build or launch a game.

Original discs are never read or copied. Imported native game data is included
only with the explicit PLAYER --game-data directory and its producer validation.

Python 3.10+ stdlib and Git only. Run writes through agent-storage. Paths naming
private inputs are explicit CLI arguments, never inferred from sibling projects.
"""
from __future__ import annotations

import argparse
import ast
import configparser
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
from typing import NamedTuple, NoReturn
import zipfile

PROJECT = Path(__file__).resolve().parents[1]
RUNTIME_FILES = ('ArTonelico.exe', 'SDL2.dll', 'libc++.dll', 'libunwind.dll', 'libwinpthread-1.dll')
EMBEDDED_PLAYER_ENTRY = {'format': 'at1-embedded-windows-v1', 'public': 'ArTonelico.exe'}
EMBEDDED_ENTRY_SOURCES = {
    'native/port_launcher.cpp', 'native/at1_launcher_frontend.hpp', 'native/at1_battle_text.hpp',
    'native/at1_player_settings.hpp', 'native/at1_utf8.hpp',
}
CURSOR_FILES = tuple('assets/cursors/at1-crystal-' + str(size) + '.rgba' for size in (32, 48, 64))
COMPONENT_LAYOUT = 'disc.at1layout'
COMPONENT_FORMAT = 'at1-native-component-data-v1'
COMPONENT_BUILDER = 'tools/build_component_data.py'
STREAM_TOOL = 'tools/install_stream_audio.py'
STREAM_NATIVE = 'at1_installed_stream.hpp'
STREAM_RUNTIME = 'runtime/include/' + STREAM_NATIVE
RPK_TOOL = 'tools/install_rpk_assets.py'
RPK_NATIVE = 'at1_installed_rpk.hpp'
RPK_RUNTIME = 'runtime/include/' + RPK_NATIVE
# Offline importer closure, not a list of runtime data formats.
LEGACY_COMPONENT_TOOLS = (COMPONENT_BUILDER, 'tools/asset_filesystem.py', 'tools/at1_pak.py', 'tools/build_game_data.py')
STREAM_COMPONENT_TOOLS = (*LEGACY_COMPONENT_TOOLS, STREAM_TOOL)
COMPONENT_TOOLS = (*STREAM_COMPONENT_TOOLS, RPK_TOOL)
SPLIT_NATIVE_FILES = (STREAM_NATIVE, RPK_NATIVE)
COMPONENT_MAX_ROWS = 4096
COMPONENT_MAX_LOGICAL = 16 << 30
COMPONENT_MAX_INDEX = 1 << 20
COMPONENT_MAX_MANIFEST = 2 << 20
COMPONENT_LAUNCHER_MAGIC = 'AT1LAY01'
COMPONENT_BOOT_FILES = ['boot.elf', COMPONENT_LAYOUT]
RETIRED_DISC_SUFFIXES = {'.iso', '.at1pak', '.pak'}
RETIRED_PAK_SOURCES = {'at1_game_data_pak.hpp', 'at1_game_data_pak.cpp'}
FRONTEND_FILES = ('native/at1_launcher_frontend.hpp', 'native/at1_launcher_frontend.cpp')
GS_ROOT = 'third_party/src/pcsx2gs/'
GS_RESOURCES = (
    'resources/README.md', 'resources/fonts/Roboto-Regular.ttf', 'resources/fonts/Roboto-Regular-copyright',
    'resources/shaders/common/ffx_a.h', 'resources/shaders/common/ffx_cas.h', 'resources/shaders/common/fxaa.fx',
    *('resources/shaders/dx11/' + n for n in ('cas.hlsl', 'convert.fx', 'imgui.fx', 'interlace.fx', 'merge.fx',
                                            'msaa_depth_resolve.fx', 'present.fx', 'shadeboost.fx', 'tfx.fx')),
)
FONT_FILES = ('assets/fonts/profiles.json', 'assets/fonts/mplusrounded1c/MPLUSRounded1c-Medium.ttf',
              'assets/fonts/mplusrounded1c/OFL.txt', 'assets/fonts/mplusrounded1c/NOTICE.txt',
              'assets/fonts/ptserifcaption/PT_Serif-Caption-Web-Regular.ttf', 'assets/fonts/ptserifcaption/OFL.txt')
READER_FILES = ('README-launcher.md', 'docs/steam-deck.md', 'docs/portable-package.md', 'config/launcher-defaults.ini')
TEXT_NATIVE_FILES = ('at1_text_bootstrap.cpp', 'at1_text_overlay.cpp', 'at1_text_bootstrap.hpp', 'at1_text_overlay.hpp', 'at1_text_flow.hpp')
RU_NATIVE_FILES = ('at1_text_source.hpp', 'at1_text_heap.hpp', 'at1_font_raster.hpp', 'at1_font_raster.cpp',
                   'at1_ui_text.hpp', 'at1_ui_text.cpp', 'at1_story_controls.hpp', 'at1_story_controls.cpp',
                   'at1_input_prompts.hpp', 'at1_input_prompts.cpp', 'at1_text_layout.hpp')
SYSTEM_UI_FILES = ('at1_system_menu.hpp', 'at1_system_menu.cpp', 'at1_native_ui.hpp', 'at1_pc_settings_model.hpp')
SYSTEM_NATIVE_FILES = (*SYSTEM_UI_FILES, 'at1_native_ui_bridge.hpp')
NAME_NATIVE_FILES = ('at1_name_text.hpp', 'at1_name_text.cpp')
TEXTURE_LABEL_NATIVE_FILES = ('at1_texture_labels.hpp', 'at1_texture_labels.cpp',
                 'at1_battle_names.hpp', 'at1_rodin_pc_font.hpp', 'at1_battle_commands.hpp', 'at1_native_packets.hpp', 'at1_caption_transport.hpp', 'at1_utf8.hpp')
TEXTURE_LABEL_PACKAGE = 'localization/ru-opening/menu.at1labels'
# Match the compiler/runtime: v2 adds a dense glyph atlas and trailing CRC.
NATIVE_LABEL_BOUNDS = {b'AT1LBL1\0': (76, 64 << 10), b'AT1LBL2\0': (80, 16 << 20)}
BATTLE_NATIVE_FILES = ('at1_battle_pointer.hpp', 'at1_battle_pointer.cpp')
COMPONENT_NATIVE_FILES = ('at1_game_data_layout.hpp', 'at1_game_data_layout.cpp')
COMPONENT_CONSUMERS = ('CMakeLists.txt', 'host/game_data_boot.hpp', 'runtime/src/disc.cpp', 'runtime/include/ps2/disc.hpp')
SLICE_OPTIONAL_GROUPS = (
    ('at1_item_effects.hpp',),
    ('at1_event_vm.hpp',),
    ('at1_event_script.hpp', 'at1_event_script.cpp'),
)
SLICE_OPTIONAL_FILES = {name for group in SLICE_OPTIONAL_GROUPS for name in group}
SLICE_NATIVE_FILES = ('at1_native_resources.hpp', 'at1_native_resources.cpp', 'at1_native_lzr.hpp', 'at1_native_lzr.cpp',
                      'at1_native_strings.hpp', 'at1_native_strings.cpp',
                      'at1_native_memory.hpp', 'at1_native_memory.cpp', 'at1_scene_registry.hpp', 'at1_scene_capture.hpp', 'at1_scene_provenance.hpp',
                      'at1_hse_owner_epoch.hpp', 'at1_hse_actor_session.hpp', 'at1_hse_owner_layout.hpp', 'at1_hse_source_signatures.hpp', 'at1_hse_hook_contexts.hpp', 'at1_hse_register_bridge.hpp', 'at1_hse_source_calls.hpp', 'at1_hse_owner_hooks.hpp', 'at1_hse_source_adapter.hpp', 'at1_hse_owner_observation.hpp',
                      'at1_hse_provisional_ranges.hpp', 'at1_hse_dma_hooks.hpp',
                      'at1_model_resource.hpp', 'at1_model_sha256.hpp', 'at1_model_resource_hooks.hpp',
                      'at1_resource_manifest.hpp', 'at1_resource_identity.hpp', 'at1_resource_provider.hpp', 'at1_resource_package.hpp', 'at1_resource_package.cpp', 'at1_resource_file.hpp', 'at1_resource_file.cpp', 'at1_native_music.hpp', 'at1_native_music.cpp', 'at1_audio_contract.hpp','at1_audio_codec.hpp', 'at1_audio_trace.hpp','at1_audio_loop_contract.hpp',
                      'at1_audio_guest_read.inc', 'at1_audio_trace.inc', 'at1_audio_replacement.inc', 'at1_audio_loop.inc', 'at1_audio_adx.inc',
                      *(name for group in SLICE_OPTIONAL_GROUPS for name in group))
SLICE_TOOLS = ('tools/instrument_model_resource_units.py', 'tools/instrument_hse_owner_units.py', 'tools/instrument_hse_dma_units.py', 'tools/instrument_resource_units.py', 'tools/instrument_audio_units.py', 'tools/build_native_resources.py',
               'tools/build_windows.py', 'tools/verify_ru_source_build.py', 'tools/instrument_fastboot_units.py',
               'tools/instrument_text_units.py', 'tools/artonelico_resources.py',
               'tools/resource_profile.py', 'tools/asset_registry.py', 'tools/game_source_bindings.py',
               'config/native-resource-profile.json')
def resource_codec_tools(resource_bytes):
    return ('tools/at1_lzr.py',) if b"Path(__file__).with_name('at1_lzr.py')" in resource_bytes else ()


def scene_source_tools(instrumenter_bytes):
    # Source closure follows the bundled consumer, not today's project roster.
    # Old self-contained resource transforms do not import this module.
    try:
        tree = ast.parse(instrumenter_bytes)
    except (SyntaxError, ValueError):
        return ()
    for node in ast.walk(tree):
        if ((isinstance(node, ast.ImportFrom) and node.module == 'instrument_scene_units')
                or (isinstance(node, ast.Import) and any(
                    alias.name == 'instrument_scene_units' for alias in node.names))):
            return ('tools/instrument_scene_units.py',)
    return ()


def edited_resource_tools(receipt):
    return ('tools/edit_native_resources.py', 'tools/asset_filesystem.py') if isinstance(receipt, dict) and receipt.get('format') == 'at1-native-resources-edited-v1' else ()


def resource_producer_tool(receipt):
    return 'tools/edit_native_resources.py' if edited_resource_tools(receipt) else 'tools/build_native_resources.py'


def slice_source_tools(registry_bytes, resource_bytes=b'', instrumenter_bytes=b'', read=None):
    """Dependency closure for current and legacy byte-bound source modules."""
    tim2 = ('tools/at1_tim2.py',) if b'from at1_tim2 import inspect_tim2' in registry_bytes else ()
    scene = scene_source_tools(instrumenter_bytes) if instrumenter_bytes else ()
    disc = ()
    if read is not None:
        if b"_sibling('at1_iso_root.py')" in read('tools/build_native_resources.py'):
            disc = ('tools/at1_pak.py', 'tools/at1_iso_root.py')
        scene = build_helper().composition_source_tools(scene, read)
    return tuple(dict.fromkeys((*SLICE_TOOLS, *tim2, *resource_codec_tools(resource_bytes), *scene, *disc)))


ADX_SOURCES = ('runtime/include/ps2/audio_clock.hpp', 'runtime/include/ps2/native_lossless_game.hpp', 'runtime/src/iop/native_adx.hpp', 'runtime/src/iop/native_adx.cpp',
               'runtime/src/iop/native_lossless_music.hpp', 'runtime/src/iop/native_lossless_music.cpp',
               'runtime/src/iop/native_lossless_reader.inc',
               'runtime/src/iop/native_lossless_manifest.inc',
               'runtime/src/iop/native_music_source.hpp',
               'runtime/src/iop/native_music_source_block.hpp',
               'runtime/src/iop/native_music_replacement.hpp',
               'runtime/src/iop/native_lossless_game.hpp', 'runtime/src/iop/native_lossless_game.cpp', 'runtime/src/iop/vendor/dr_flac.h')
SLICE_RECEIPTS = {'resource': 'at1-resource-instrumentation.json', 'audio': 'at1-audio-instrumentation.json'}
RESOURCE_CURRENT_HOOK_PCS = frozenset({
    '00102298', '0010243C', '001037F0', '001AF104', '001AF14C',
    '00127F08', '00128728', '001B248C', '001B24B0',
    '003D5BB8', '003D70DC', '003D7158', '003D7178',
    '0010694C', '00126790', '00125C00', '001DB6E8',
    '0014EFE4', '0014F0D4', '0014F4A0', '0014FDA8', '002DBAF0',
    '002DBB60', '002DBB7C', '002DD488', '002DD6C0', '001003C0',
})


RESOURCE_OPTIONAL_HOOK_PCS = {
    'at1_item_effects.hpp': {'00184FF4', '0031ABE0', '00327DA0'},
    'at1_event_script.hpp': {'00195D4C', '00195DA0'},
    'at1_event_vm.hpp': {'00194FD0', '00195040'},
}


def resource_hook_roster(hooks, archived_slice_files=()):
    expected = set(RESOURCE_CURRENT_HOOK_PCS)
    for module, markers in RESOURCE_OPTIONAL_HOOK_PCS.items():
        if module in archived_slice_files:
            expected.update(markers)
    return isinstance(hooks, dict) and set(hooks) == expected


RESOURCE_ELF_SHA = '2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15'
RESOURCE_BLOB = {'size': 159008, 'sha256': 'b743513dafc1b53a23cd0bc374d7ff2d274bd7a60b595c70ac8589c5878d0071'}
TEXTURE_LOCALE_MANIFEST = 'localization/ru-opening/texture-localization.json'
BUNDLED_ART_DIR = 'HD-Art'
BUNDLED_ART_MANIFEST = BUNDLED_ART_DIR + '/manifest.json'
BUNDLED_ART_FORMAT = 'at1-optional-hd-art-v1'
BUNDLED_ART_TOOL = 'tools/index_hd_pack.py'
BUNDLED_ART_MANIFEST_LIMIT = 4 << 20
HD_NATIVE_SOURCES = {
    **{'native/' + name: 'runtime/src/gs/gpu/' + name for name in
       ('at1_hd_textures.hpp', 'at1_hd_textures.cpp', 'at1_hd_gpu.inc', 'at1_hd_xxhash.h', 'at1_dds_file.hpp', 'at1_dds.hpp')},
    'src/pcsx2_replacement_key.hpp': 'runtime/src/gs/gpu/pcsx2_replacement_key.hpp',
    'native/at1_hd_replacement_stream.hpp': 'runtime/src/gs/gpu/replacement_stream.hpp',
}
HD_SAMPLING_SOURCE = 'native/at1_hd_sampling.wgsl'
NAME_SOURCE_TOOLS = ('tools/instrument_name_text_units.py', 'tools/instrument_text_units.py',
                     'tools/compile_native_text_overlay.py', 'tools/compile_native_ui_text.py',
                     'tools/artonelico_resources.py')


def name_source_tools(read):
    return build_helper().composition_source_tools(NAME_SOURCE_TOOLS, read)
# Match the runtime readers' bounds. Package semantics/source bytes are checked
# by the compiler/runtime, not reinterpreted or blessed by this ZIP writer.
RU_PACKAGES = (
    ('ru_opening_package', 'localization/ru-opening/opening.at1ru', b'AT1RU03\0', 64 << 20),
    ('ru_ui_package', 'localization/ru-opening/basic-ui.at1ui', b'AT1UI01\0', 32 << 20),
)
# Windows 10/11 components, not an arbitrary '*.dll' exemption. API sets are OS contracts.
SYSTEM_DLLS = set(('advapi32 bcrypt bcryptprimitives combase comdlg32 d3d11 d3d12 d3dcompiler_47 dxgi gdi32 '
                   'imm32 kernel32 msvcrt ntdll ole32 oleaut32 opengl32 rpcrt4 setupapi shell32 user32 userenv '
                   'version winmm ws2_32').split())
RU_OPENING_EDITS = 'localization/ru-opening/opening.at1text'
RU_OPENING_EDITS_LIMIT = 4 << 20
RU_OPENING_EDITS_DOC = 'localization/EDITABLE_DIALOGUE.md'
PC_SETTINGS_TEXT_HEADER = 'native/at1_pc_settings_text.hpp'
PC_SETTINGS_TEXT_SAMPLE = 'localization/pc-settings.lang'
PC_SETTINGS_TEXT_GUIDE = 'docs/native-pc-settings-model.md'
RU_BATTLE_TEXT = 'localization/ru-opening/battle.at1text'
RU_BATTLE_TEXT_HEADER = 'native/at1_battle_text.hpp'
RU_BATTLE_TEXT_DOC = 'docs/native-battle-captions.md'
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
                   '.json', '.ini', '.patch', '.ps1', '.sh', '.cmake', '.wgsl', '.ttf', '.svg', '.rgba', '.html'}
FORBIDDEN_SUFFIXES = {*RETIRED_DISC_SUFFIXES, '.elf', '.rpk', '.evd', '.a', '.o', '.obj', '.exe', '.dll', '.pdb', '.map',
                      '.pyc', '.csv', '.tsv', '.xlsx', '.at1ovl', '.at1ru', '.at1text', '.at1ui', '.at1labels', '.at1layout', '.at1res', '.dds', '.zip', '.bin', '.idx', '.ps2'}
SHA = re.compile(r'[0-9a-f]{64}\Z')


def fail(message) -> NoReturn:
    raise ValueError(message)


def safe_name(name: str) -> str:
    """One canonical Windows-safe POSIX member; no ADS, traversal or alias names."""
    if not isinstance(name, str) or not name or '\\' in name or ':' in name or '\x00' in name:
        fail('unsafe relative path: ' + repr(name))
    p = PurePosixPath(name)
    if p.is_absolute() or p.as_posix() != name or any(x in {'', '.', '..'} for x in p.parts):
        fail('unsafe relative path: ' + repr(name))
    for part in p.parts:
        if (part.endswith((' ', '.')) or any(ord(c) < 32 or c in '<>"|?*' for c in part)
                or part.split('.')[0].upper() in {'CON', 'PRN', 'AUX', 'NUL', *(f'COM{i}' for i in range(1, 10)),
                                                 *(f'LPT{i}' for i in range(1, 10))}):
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


def digest(path: Path) -> str:
    h = hashlib.sha256()
    with path.open('rb') as stream:
        for chunk in iter(lambda: stream.read(4 << 20), b''):
            h.update(chunk)
    return h.hexdigest()


def binding(path: Path) -> dict:
    return {'size': path.stat().st_size, 'sha256': digest(path)}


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


def git(root: Path, *args: str) -> bytes:
    return subprocess.check_output(['git', '-C', str(root), *args], stderr=subprocess.PIPE)


def source_identity(root: Path, binding_path: Path, project: Path) -> dict:
    cfg = load_json(binding_path)
    if cfg.get('format') == 'at1-source-tree-v1':
        return build_helper().source_tree_binding().validate(root, binding_path)
    revision = cfg.get('base_revision', '')
    if not re.fullmatch('[0-9a-f]{40}', revision) or git(root, 'rev-parse', 'HEAD').decode().strip() != revision:
        fail('source binding revision drift: ' + str(root))
    files = cfg.get('files')
    if not isinstance(files, dict) or not files:
        fail('missing source binding files')
    for name, expected in files.items():
        path = contained(root, name)
        if not isinstance(expected, str) or not SHA.fullmatch(expected) or digest(path) != expected:
            fail('source binding content drift: ' + name)
    changed = set(git(root, 'diff', '--relative', '--name-only', '-z', 'HEAD', '--', '.').decode().split('\0')) - {''}
    changed |= set(git(root, 'ls-files', '--others', '--exclude-standard', '-z', '--', '.').decode().split('\0')) - {''}
    diff = hashlib.sha256(git(root, 'diff', '--relative', '--binary', 'HEAD', '--', '.')).hexdigest()
    if changed != set(files) or cfg.get('diff_sha256') != diff:
        fail('source binding path/diff drift: ' + str(root))
    patches = cfg.get('patches', [])
    if not isinstance(patches, list) or not patches:
        fail('missing reviewed source patches')
    for item in patches:
        if not isinstance(item, dict) or set(item) != {'path', 'sha256'}:
            fail('invalid source patch binding')
        path = contained(project, item['path'])
        if digest(path) != item.get('sha256'):
            fail('source patch drift: ' + item['path'])
    return {'revision': revision, 'modified_files': files, 'diff_sha256': diff, 'patches': patches}


def build_helper():
    spec = importlib.util.spec_from_file_location('_at1_export_builder', Path(__file__).with_name('build_windows.py'))
    helper = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(helper)
    return helper


RESOURCE_DIRECTORY_TOOLS = ('tools/resource_directory.py', 'tools/asset_filesystem.py')
RESOURCE_DIRECTORY_FORMAT = 'at1-native-resources-directory-v1'


def resource_directory_helper():
    spec = importlib.util.spec_from_file_location('_at1_export_resource_directory', Path(__file__).with_name('resource_directory.py'))
    helper = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(helper)
    return helper


def verify_resource_directory(archive, names, selected, resource, files):
    """Bounded captured index/ordinal bytes, then the same compiled blob identity.

    This is self-consistency with the build receipt, not signer authentication.
    No archived Python is executed and no extraction paths are opened.
    """
    helper = resource_directory_helper()
    prefix = 'game-data/fonts.at1res/'
    size, count = selected.get('blob_bytes'), selected.get('asset_count')
    if (type(size) is not int or not 128 <= size <= helper.MAX_BYTES
            or type(count) is not int or not 1 <= count <= helper.MAX_COUNT):
        fail('native resource directory bounds')
    index_size = 128 + count * 224
    if index_size > size:
        fail('native resource directory index bounds')
    expected = {prefix + 'index.at1res', *(prefix + f'{i:08d}.bin' for i in range(count))}
    actual = {n for n in names if n.startswith(prefix)}
    if actual != expected or prefix[:-1] in names:
        fail('native resource directory inventory mismatch')
    if resource.get('files') != {n:files.get(n) for n in expected}:
        fail('native resource directory file bindings')
    tools = resource.get('layout_tools')
    if (not isinstance(tools,dict) or set(tools) != set(RESOURCE_DIRECTORY_TOOLS)
            or any(not isinstance(v,dict) or set(v)!={'size','sha256'}
                   or type(v['size']) is not int or v['size']<=0
                   or not isinstance(v['sha256'],str) or not SHA.fullmatch(v['sha256']) for v in tools.values())):
        fail('native resource directory tool bindings')
    def read(name, length):
        if archive.getinfo(name).file_size != length:
            fail('native resource directory member length')
        with archive.open(name) as stream:
            data=stream.read(length+1)
        if len(data)!=length:
            fail('native resource directory short read')
        return data
    index=read(prefix+'index.at1res',index_size)
    if struct.unpack_from('<8s6I',index) != (b'AT1RES01',1,count,224,128,index_size,size):
        fail('native resource directory index geometry')
    chunks=[index]; end=index_size
    for i in range(count):
        row=128+224*i
        ordinal=struct.unpack_from('<I',index,row+128)[0]
        length,offset=struct.unpack_from('<II',index,row+140)
        if ordinal!=i or offset!=end or not 16<=length<=helper.MAX_ASSET or length>size-end:
            fail('native resource directory extent bounds')
        chunks.append(read(prefix+f'{i:08d}.bin',length));end+=length
    if end!=size:
        fail('native resource directory payload end')
    helper.split_bytes(b''.join(chunks),selected['blob_sha256'])
    return expected


def verified_source_files(identity: dict) -> dict:
    """Committed native files and reviewed patches have equal provenance."""
    if 'source_files' not in identity:
        if identity.get('binding_format') == 'at1-source-tree-v1':
            fail('complete source-tree inventory missing')
        return identity['modified_files']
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


def pe_imports(path: Path) -> dict:
    """Strict PE32+ import and delay-import reader; does not load any executable."""
    data = path.read_bytes()
    try:
        if data[:2] != b'MZ':
            fail('not a PE image')
        pe = struct.unpack_from('<I', data, 0x3c)[0]
        if data[pe:pe + 4] != b'PE\0\0':
            fail('invalid PE signature')
        machine, count = struct.unpack_from('<HH', data, pe + 4)
        optsize = struct.unpack_from('<H', data, pe + 20)[0]
        opt = pe + 24
        if machine != 0x8664 or struct.unpack_from('<H', data, opt)[0] != 0x20b or optsize < 240 or count > 96:
            fail('expected x64 PE32+ image')
        sections = []
        for i in range(count):
            at = opt + optsize + 40 * i
            vsize, rva, size, raw = struct.unpack_from('<4I', data, at + 8)
            if raw + size > len(data):
                fail('PE section outside file')
            sections.append((rva, size, raw))

        def at(rva, size):
            for start, length, raw in sections:
                if start <= rva and rva + size <= start + length:
                    return raw + rva - start
            fail('unmapped PE RVA')

        def name(rva):
            start = at(rva, 1)
            end = data.find(b'\0', start, min(start + 256, len(data)))
            if end < 0:
                fail('unterminated PE import name')
            value = data[start:end].decode('ascii').lower()
            if not re.fullmatch(r'[a-z0-9_.+\-]+\.dll', value):
                fail('invalid PE import name')
            at(rva, end - start + 1)
            return value

        result = {}
        for kind, index, width in [('imports', 1, 20), ('delay_imports', 13, 32)]:
            rva, size = struct.unpack_from('<II', data, opt + 112 + 8 * index)
            names = set()
            if bool(rva) != bool(size):
                fail('invalid PE directory')
            if rva:
                if size > 1 << 20:
                    fail('oversized PE import directory')
                start = at(rva, size)
                for offset in range(0, size - width + 1, width):
                    fields = struct.unpack_from('<' + 'I' * (width // 4), data, start + offset)
                    if not any(fields):
                        break
                    if kind == 'delay_imports' and fields[0] != 1:
                        fail('unsupported non-RVA delay imports')
                    names.add(name(fields[3] if kind == 'imports' else fields[1]))
                else:
                    fail('unterminated PE import directory')
            result[kind] = sorted(names)
        return result
    except (struct.error, UnicodeError, ValueError) as error:
        raise ValueError('PE dependency inventory failed for ' + path.name + ': ' + str(error)) from error


class ComponentSlice(NamedTuple):
    source: Path
    offset: int
    size: int
    sha256: str

    def copy_to(self, output):
        # Keep the archive member as a range in its read-only source file.
        with self.source.open('rb') as source:
            source.seek(self.offset)
            left = self.size
            while left:
                chunk = source.read(min(left, 1 << 20))
                if not chunk:
                    fail('short read while writing a split component: ' + self.source.name)
                output.write(chunk)
                left -= len(chunk)


class Payload:
    def __init__(self):
        self.files = {}
        self.inventory = {}
        self.folded = set()

    def add(self, name: str, value: Path | bytes | ComponentSlice):
        safe_name(name)
        if name.casefold() in self.folded:
            fail('duplicate/case-colliding payload member: ' + name)
        self.folded.add(name.casefold())
        self.files[name] = value
        self.inventory[name] = ({'size': value.size, 'sha256': value.sha256} if isinstance(value, ComponentSlice)
                                else binding(value) if isinstance(value, Path)
                                else {'size': len(value), 'sha256': hashlib.sha256(value).hexdigest()})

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
    cfg = load_json(contained(project, 'assets/fonts/profiles.json'))
    if cfg.get('path_base') != 'project_root' or not cfg.get('profiles'):
        fail('font profile path_base/profiles drift')
    for profile in cfg['profiles']:
        for field, hash_field in [('file', 'sha256'), ('license_file', 'license_sha256')]:
            path = contained(project, profile[field])
            if not profile[field].startswith('assets/fonts/') or digest(path) != profile[hash_field]:
                fail('font/license profile content drift: ' + profile[field])
        if profile.get('copyright_file'):
            contained(project, profile['copyright_file'])
    for name in FONT_FILES:
        contained(project, name)
    payload.tree(project / 'assets/fonts', 'assets/fonts')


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
    if 'game_data' in cfg['launcher']:
        fail('launcher defaults must use game-data autodetection; use launcher --game-data DIR for an override')
    # Includes future optional translation paths: no source/workspace absolute defaults.
    for key, value in cfg['launcher'].items():
        if value and (value.startswith(('/', '\\')) or ':' in value or '..' in PurePosixPath(value).parts):
            fail('nonportable launcher default: ' + key)


def player_defaults(project: Path, textures: str | None, renderer: str | None = None) -> bytes:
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
    if renderer not in (None, 'native', 'pcsx2'):
        fail('renderer must be native or pcsx2')
    selected_renderer = renderer if renderer is not None else ('native' if textures is not None else None)
    if selected_renderer is not None:
        # An asset path must not silently change which renderer executes the game.
        text, count = re.subn(r'^\s*renderer\s*=[^\r\n]*$', 'renderer='+selected_renderer, text, flags=re.M)
        if count == 0:
            text += '\nrenderer='+selected_renderer+'\n'
        elif count != 1:
            fail('canonical INI must have at most one renderer entry')
    return text.encode('utf-8')


def receipt_payload(root: Path, receipt: dict, required: set[str], allowed: set[str] | None = None):
    values = receipt.get('payload')
    if receipt.get('status') != 'built' or not isinstance(values, dict):
        fail('build receipt must have status=built and payload inventory')
    # Validate ALL paths, even debug artifacts which will not be exported.
    for name in values:
        safe_name(name)
    if not required <= set(values) or (allowed is not None and not set(values) <= allowed):
        fail('required payload inventory mismatch: ' + str(root))
    for name in required:
        check_binding(contained(root, name), values[name], name)


def validate_project_binding(project: Path, record: dict, relative: str):
    # Producer paths are historical provenance, not a license to read siblings.
    if not isinstance(record, dict) or not isinstance(record.get('path'), str):
        fail('missing build source binding: ' + relative)
    if Path(record.get('path', '')).name != Path(relative).name:
        fail('build source path mismatch: ' + relative)
    check_binding(contained(project, relative), {k: record.get(k) for k in ('size', 'sha256')}, relative)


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
            or getattr(args, 'native_labels_package', None) is None or getattr(args, 'renderer', None) not in (None, 'native')):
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
    if magic not in NATIVE_LABEL_BOUNDS:
        fail('native labels package magic mismatch')
    minimum, maximum = NATIVE_LABEL_BOUNDS[magic]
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


def runtime_native_path(name: str) -> str:
    if name == 'at1_player_settings.hpp':
        return 'host/' + name
    if name == 'at1_native_ui_bridge.hpp':
        return 'runtime/src/gs/gpu/' + name
    return 'runtime/' + ('src/' if name.endswith('.cpp') else 'include/') + name


def component_data_reference(read):
    # Any runtime with a disc consumer must use the current layout reader;
    # absence of the old PAK module alone does not make an ISO runtime current.
    return (b'runtime/src/at1_game_data_layout.cpp' in read('CMakeLists.txt')
            or any(map(read, COMPONENT_CONSUMERS[1:])))


def component_split_readers(bound, read_runtime, runtime_present=lambda _: False):
    layout = read_runtime('runtime/src/at1_game_data_layout.cpp')
    return tuple(name for name in SPLIT_NATIVE_FILES if runtime_native_path(name) in bound
                 or runtime_present(runtime_native_path(name)) or build_helper().includes_native_header(layout, name))


def component_tool_closure(read, present, readers):
    builder = read(COMPONENT_BUILDER) if present(COMPONENT_BUILDER) else b''
    return (*LEGACY_COMPONENT_TOOLS, *(tool for tool, reader in ((STREAM_TOOL, STREAM_NATIVE), (RPK_TOOL, RPK_NATIVE))
             if reader in readers or present(tool) or ('import ' + Path(tool).stem).encode() in builder))


def refuse_retired_pak_sources(names, read=None):
    if (any(PurePosixPath(name).name.casefold() in RETIRED_PAK_SOURCES for name in names)
            or read is not None and any(any(stem.encode() in source for stem in RETIRED_PAK_SOURCES)
                   for source in map(read, COMPONENT_CONSUMERS))):
        fail('retired AT1PAK runtime consumer; build with AT1LAY01 component data')


def validate_native_sources(args, runtime: dict, ru_requested: bool, name_hooks=False, system_hooks=False,
                            texture_label_hooks=False, component_data=False) -> dict:
    # A settled legacy runtime without these modules remains exportable. Once
    # any RU module is staged (or RU payload requested), require the whole set.
    ru_runtime = ru_requested or any((args.runtime_source / runtime_native_path(n)).exists()
                                    or (args.runtime_source / runtime_native_path(n)).is_symlink()
                                    for n in RU_NATIVE_FILES)
    # Names are a separate optional pair, not an enlargement of the legacy RU
    # group. Either mirror, a binding or an enabled producer makes it mandatory.
    name_runtime = name_hooks or any(
        runtime_native_path(n) in verified_source_files(runtime)
        or any((root / path).exists() or (root / path).is_symlink() for root, path in (
            (args.project, 'native/' + n), (args.runtime_source, runtime_native_path(n))))
        for n in NAME_NATIVE_FILES)
    # The native original-menu consumer is independent of the legacy RU set.
    # Public project sources alone do not require an older runtime to stage it.
    cmake = args.runtime_source / 'CMakeLists.txt'
    system_source = args.runtime_source / 'runtime/src/system.cpp'
    labels_runtime = (texture_label_hooks or (cmake.is_file() and 'runtime/src/at1_texture_labels.cpp' in cmake.read_text())
                      or (system_source.is_file() and 'at1_texture_labels' in system_source.read_text()) or any(
        runtime_native_path(n) in verified_source_files(runtime)
        or (args.runtime_source / runtime_native_path(n)).exists()
        or (args.runtime_source / runtime_native_path(n)).is_symlink() for n in TEXTURE_LABEL_NATIVE_FILES
        if n not in build_helper().HOST_SUPPORT_HEADERS))
    system_runtime = system_hooks or labels_runtime or (cmake.is_file() and 'runtime/src/at1_system_menu.cpp' in cmake.read_text()) or any(
        runtime_native_path(n) in verified_source_files(runtime)
        or (args.runtime_source / runtime_native_path(n)).exists()
        or (args.runtime_source / runtime_native_path(n)).is_symlink()
        for n in SYSTEM_NATIVE_FILES)
    battle_runtime = any(runtime_native_path(n) in verified_source_files(runtime)
                         or (args.runtime_source / runtime_native_path(n)).exists()
                         or (args.runtime_source / runtime_native_path(n)).is_symlink()
                         for n in BATTLE_NATIVE_FILES)
    bound_files = verified_source_files(runtime)
    def read_runtime(name):
        path = args.runtime_source / name
        return contained(args.runtime_source, name).read_bytes() if path.exists() or path.is_symlink() else b''
    refuse_retired_pak_sources(bound_files, read_runtime)
    component_runtime = component_data or component_data_reference(read_runtime) or any(
        runtime_native_path(n) in bound_files or (args.runtime_source / runtime_native_path(n)).exists()
        or (args.runtime_source / runtime_native_path(n)).is_symlink() for n in COMPONENT_NATIVE_FILES)
    if component_runtime and b'runtime/src/at1_game_data_layout.cpp' not in read_runtime('CMakeLists.txt'):
        fail('native component game-data source absent from runtime CMake consumer')
    split_readers = component_split_readers(bound_files, read_runtime)
    slices = any(runtime_native_path(n) in verified_source_files(runtime)
                 or (args.runtime_source/runtime_native_path(n)).exists()
                 or (args.runtime_source/runtime_native_path(n)).is_symlink() for n in SLICE_NATIVE_FILES)
    optional_slices = {n for group in SLICE_OPTIONAL_GROUPS if any(
        runtime_native_path(member) in bound_files or (args.runtime_source / runtime_native_path(member)).exists()
        or (args.runtime_source / runtime_native_path(member)).is_symlink() for member in group)
        for n in group}
    slice_names = tuple(n for n in SLICE_NATIVE_FILES if n not in SLICE_OPTIONAL_FILES or n in optional_slices)
    names = (*TEXT_NATIVE_FILES, *(RU_NATIVE_FILES if ru_runtime else ()),
             *(TEXTURE_LABEL_NATIVE_FILES if labels_runtime else ()),
             *(SYSTEM_NATIVE_FILES if system_runtime else ()),
             *(NAME_NATIVE_FILES if name_runtime else ()), *(BATTLE_NATIVE_FILES if battle_runtime else ()),
             *(COMPONENT_NATIVE_FILES if component_runtime else ()), *split_readers,
             *(slice_names if slices else ()))
    if any((args.runtime_source / n).exists() or (args.runtime_source / n).is_symlink()
           for n in ('host/at1_player_settings.hpp', 'host/settings.hpp')):
        names += ('at1_player_settings.hpp',)
    result = {}
    for name in names:
        public, staged = 'native/' + name, runtime_native_path(name)
        canonical = digest(contained(args.project, public))
        if canonical != digest(contained(args.runtime_source, staged)):
            fail('canonical native/runtime source mismatch: ' + name)
        if (ru_runtime or name in (*SYSTEM_NATIVE_FILES, *TEXTURE_LABEL_NATIVE_FILES, *NAME_NATIVE_FILES, *BATTLE_NATIVE_FILES,
                                   *COMPONENT_NATIVE_FILES, *SPLIT_NATIVE_FILES, *SLICE_NATIVE_FILES)) and bound_files.get(staged) != canonical:
            fail('canonical native source missing from runtime binding: ' + staged)
        result[public] = canonical
    for public, staged in build_helper().host_support_sources(args.runtime_source, verified_source_files(runtime)).items():
        canonical = digest(contained(args.project, public))
        if digest(contained(args.runtime_source, staged)) != canonical:
            fail('host support canonical/runtime source mismatch: ' + staged)
        if verified_source_files(runtime).get(staged) != canonical:
            fail('host support runtime binding missing or changed: ' + staged)
        result[public] = canonical
    if system_runtime and 'runtime/src/at1_system_menu.cpp' not in contained(args.runtime_source, 'CMakeLists.txt').read_text():
        fail('native System source absent from runtime CMake consumer')
    if labels_runtime:
        if 'runtime/src/at1_texture_labels.cpp' not in contained(args.runtime_source, 'CMakeLists.txt').read_text():
            fail('native texture-label source absent from runtime CMake consumer')
        build_helper().texture_label_source_files(args.project)
    if slices:
        build_helper().resource_profile(args.project).validate_manifest(args.project)
        cmake = contained(args.runtime_source, 'CMakeLists.txt').read_text()
        for name in (*ADX_SOURCES, *(runtime_native_path(n) for n in slice_names)):
            path = contained(args.runtime_source, name)
            if digest(path)!=verified_source_files(runtime).get(name) or (name.endswith('.cpp') and name not in cmake):
                fail('native slice runtime binding/CMake consumer missing: '+name)
        for name in slice_source_tools(contained(args.project, 'tools/asset_registry.py').read_bytes(),
                                       contained(args.project, 'tools/artonelico_resources.py').read_bytes(),
                                       contained(args.project, 'tools/instrument_resource_units.py').read_bytes(),
                                       lambda name: contained(args.project, name).read_bytes()):
            contained(args.project, name)
    if component_runtime:
        for name in COMPONENT_CONSUMERS:
            if digest(contained(args.runtime_source, name)) != bound_files.get(name):
                fail('native component game-data consumer absent from runtime binding: ' + name)
        tools = (COMPONENT_TOOLS if component_data else component_tool_closure(
            lambda n: contained(args.project, n).read_bytes(),
            lambda n: (args.project / n).exists() or (args.project / n).is_symlink(), split_readers))
        for name in tools:
            contained(args.project, name)
    hd = any(name in bound_files or (args.runtime_source / name).exists()
             or (args.runtime_source / name).is_symlink()
             for name in HD_NATIVE_SOURCES.values() if '/at1_hd_' in name)
    if (getattr(args, 'textures', None) is not None and not hd
            and getattr(args, 'renderer', None) != 'pcsx2'):
        fail('native HD textures require a native HD runtime')
    if hd:
        for public, mirror in HD_NATIVE_SOURCES.items():
            canonical = contained(args.project, public)
            staged = contained(args.runtime_source, mirror)
            value = digest(canonical)
            if mirror not in bound_files or digest(staged) != value or bound_files[mirror] != value:
                fail('canonical native/runtime source binding mismatch: ' + mirror)
            result[public] = value
        fragment = contained(args.project, HD_SAMPLING_SOURCE)
        code = fragment.read_bytes().strip()
        shader = contained(args.runtime_source, 'runtime/src/gs/gpu/gs.wgsl')
        if not code or shader.read_bytes().count(code) != 1:
            fail('canonical native HD sampling/runtime shader mismatch')
        if 'runtime/src/gs/gpu/at1_hd_textures.cpp' not in contained(args.runtime_source, 'CMakeLists.txt').read_text():
            fail('native HD source absent from runtime CMake consumer')
        result[HD_SAMPLING_SOURCE] = digest(fragment)
    return result


def system_hook_sources(hooks: dict, record: dict, canonical: dict, bound: dict) -> dict:
    """Bind System ownership to the UI producer without inferring it from staging."""
    if not isinstance(hooks, dict) or not isinstance(record, dict):
        fail('System UI producer metadata must be an object')
    modules, staged = record.get('module_sources', {}), hooks.get('staged_module_sources', {})
    owned = ('system_widgets' in record
             or any((isinstance(modules, dict) and 'native/' + n in modules)
                    or (isinstance(staged, dict) and runtime_native_path(n) in staged) for n in SYSTEM_UI_FILES))
    if not owned:
        return {}
    expected = {}
    for name in SYSTEM_UI_FILES:
        value = canonical.get('native/' + name)
        path = runtime_native_path(name)
        if not isinstance(value, str) or not SHA.fullmatch(value) or bound.get(path) != value:
            fail('System UI canonical/runtime source binding mismatch: ' + name)
        expected[path] = value
    if (not isinstance(record.get('system_widgets'), dict)
            or not isinstance(modules, dict) or not isinstance(staged, dict)
            or any(modules.get('native/' + n) != expected[runtime_native_path(n)]
                   or staged.get(runtime_native_path(n)) != expected[runtime_native_path(n)]
                   for n in SYSTEM_UI_FILES)):
        fail('System UI producer module inventory mismatch')
    return expected


def validate_name_hooks(args, native: dict, runtime: dict, canonical: dict) -> dict:
    hooks = native['name_text_hooks']
    if not isinstance(hooks, dict):
        fail('invalid name_text_hooks producer metadata')
    if not {'text_hooks', 'ui_text_hooks'} <= set(native):
        fail('name_text_hooks requires text_hooks and ui_text_hooks producer metadata')
    script = NAME_SOURCE_TOOLS[0]
    validate_project_binding(args.project, hooks.get('script'), script)
    staged = hooks.get('staged_module_sources')
    if not isinstance(staged, dict) or set(staged) != {runtime_native_path(n) for n in NAME_NATIVE_FILES}:
        fail('name_text_hooks staged_module_sources inventory mismatch')
    for name in NAME_NATIVE_FILES:
        path = runtime_native_path(name)
        expected = staged[path]
        if (not isinstance(expected, str) or not SHA.fullmatch(expected)
                or expected != digest(contained(args.runtime_source, path))
                or expected != canonical.get('native/' + name) or expected != verified_source_files(runtime).get(path)):
            fail('name_text_hooks canonical/runtime source binding mismatch: ' + path)
    # Staging a module does not establish that its AOT hook was enabled. Only
    # explicit producer metadata produces this normalized (path-free) evidence.
    return {'script': binding(contained(args.project, script)), 'staged_module_sources': staged}


def non_source_member(name: str) -> bool:
    return (Path(name).suffix.lower() in FORBIDDEN_SUFFIXES
            or 'game-data' in PurePosixPath(name.casefold()).parts[:-1]
            or re.fullmatch(r'(?:unit_[0-9a-fA-F]{4}|table)\.cpp', Path(name).name) is not None)


def included_upstream_source(name: str, gs=False) -> bool:
    # Use the same source-only boundary for creation and archive readback.
    return ((not gs or name.startswith(GS_ROOT) or name in {'LICENSE', 'THIRD_PARTY.md'})
            and '/shadercache/' not in name)


def add_source_tree(payload: Payload, root: Path, identity: dict, prefix: str, gs=False):
    names = set(git(root, 'ls-tree', '-r', '--name-only', '-z', 'HEAD').decode().split('\0')) - {''}
    names |= set(verified_source_files(identity))
    for name in sorted(names):
        safe_name(name)
        if not included_upstream_source(name, gs):
            continue
        if non_source_member(name):
            fail('non-source upstream member: ' + name)
        payload.file(root, name, prefix + '/' + name)


def add_project_sources(payload: Payload, project: Path, *, exclude=()):
    roots = {'tools', 'tests', 'native', 'src', 'patches', 'config', 'docs', 'localization', 'third_party'}
    paths = sorted(project.rglob('*'))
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
        if parts[0] == 'native':
            refuse_retired_pak_sources((name,))
        # Vendored headers may carry LICENSE.MIT, COPYING.vendor or extensionless
        # NOTICE files. Keep those alongside their source without admitting
        # original game/binary suffixes merely because of a license-like name.
        notice = (re.match(r'^(?:licen[cs]e|copying|copyright|notices?)(?:[.-]|$)', path.name, re.IGNORECASE) is not None
                  and not non_source_member(name))
        if len(parts) == 1:
            # These archive-specific documents are generated below. A source
            # checkout may itself have come from an earlier SOURCE export.
            if path.name.casefold() in {'source-build.md', 'notices.md'}:
                continue
            selected = path.suffix == '.md' or notice
        else:
            selected = parts[0] in roots and (path.suffix.lower() in SOURCE_SUFFIXES or notice)
            if parts[0] == 'localization':
                selected = path.suffix == '.md'  # workbook/data are deliberately private
        if not selected:
            continue
        if any(x.casefold() in {'private', 'generated', 'overlays', 'workbook', 'packets', 'artifacts'} for x in parts):
            continue
        if re.fullmatch(r'(?:unit_[0-9a-fA-F]{4}|table)\.cpp', path.name):
            fail('generated game C++ in project source roster: ' + name)
        payload.file(project, name)


def add_notices(payload: Payload, args):
    payload.file(args.runtime_source, 'LICENSE', 'licenses/runtime/LICENSE')
    payload.file(args.runtime_source, 'runtime/src/ipu/NOTICE', 'licenses/runtime/ipu-NOTICE')
    if (args.runtime_source / 'runtime/src/gs/gpu/at1_hd_xxhash.h').is_file():
        header = contained(args.runtime_source, 'runtime/src/gs/gpu/at1_hd_xxhash.h').read_bytes()
        end = header.find(b'*/')
        if not header.startswith(b'/*') or end < 0 or b'BSD 2-Clause License' not in header[:end]:
            fail('missing xxHash BSD notice')
        payload.add('licenses/runtime/xxhash-LICENSE.txt', header[:end + 2] + b'\n')
    if not getattr(args, 'native_only', False):
        # Every upstream GS license/copyright file, retaining relative identity.
        names = git(args.gs_source, 'ls-tree', '-r', '--name-only', '-z', 'HEAD').decode().split('\0')
        required = GS_ROOT + 'pcsx2/COPYING.GPLv3'
        if required not in names:
            fail('missing PCSX2 GPL source license')
        for name in sorted(n for n in names if n and (n.startswith(GS_ROOT) or n == 'LICENSE')):
            if any(word in Path(name).name.lower() for word in ('license', 'copying', 'copyright', 'notice')):
                payload.file(args.gs_source, name, 'licenses/gs/' + name)
    if args.player:
        for name in ('LICENSE.TXT', 'x86_64-w64-mingw32/share/mingw32/COPYING.MinGW-w64-runtime.txt',
                     'x86_64-w64-mingw32/share/mingw32/COPYING.winpthreads.txt'):
            payload.file(args.mingw_root, name, 'licenses/llvm-mingw/' + name)
        payload.file(args.sdl_root, 'include/SDL2/SDL.h', 'licenses/SDL2/SDL.h')
        # wgpu's binary release omits licensing. Require separately prepared upstream
        # license texts AND a dependency notice inventory; never silently omit them.
        for name in ('LICENSE.MIT', 'LICENSE.APACHE', 'NOTICE'):
            if contained(args.wgpu_notices, name).stat().st_size == 0:
                fail('empty wgpu notice: ' + name)
        payload.tree(args.wgpu_notices, 'licenses/wgpu')


def inventory_dependencies(payload: Payload, gs_source: Path) -> dict:
    images = {name: path for name, path in payload.files.items() if Path(name).suffix.lower() in {'.exe', '.dll'}}
    roots = {name.casefold(): name for name in images if '/' not in name}
    result = {}
    for name, path in images.items():
        info = pe_imports(path)
        resolutions = {}
        for kind, deps in info.items():
            for dep in deps:
                if dep in roots:
                    resolution = roots[dep]
                elif dep.removesuffix('.dll') in SYSTEM_DLLS or dep.startswith(('api-ms-win-', 'ext-ms-win-')):
                    resolution = 'Windows 10/11 system component'
                elif kind == 'delay_imports' and dep == 'dxcompiler.dll' and name == 'gs/pcsx2gs.dll':
                    bridge = contained(gs_source, GS_ROOT + 'pcsx2-gs/compat/Bridge.cpp').read_text(encoding='utf-8')
                    if not re.search(r'GSopen\(options,\s*GSRendererType::DX11,', bridge):
                        fail('unbundled dxcompiler.dll requires reviewed DX11-only GS bridge')
                    resolution = 'not shipped: DX12-only delayed import; bound bridge opens DX11 explicitly'
                else:
                    fail('unbundled runtime dependency: ' + name + ' -> ' + dep)
                resolutions[kind + ':' + dep] = resolution
        result[name] = {**info, 'resolutions': resolutions}
    result['dynamic_loads'] = {'wgpu': 'statically linked; no wgpu_native.dll requirement',
                               'live_compilers': 'EE/VU live compilation disabled at game startup',
                               'limits': 'PE closure is not a GPU/audio/gameplay/Proton acceptance test'}
    if 'gs/pcsx2gs.dll' in payload.files:
        result['dynamic_loads']['gs/pcsx2gs.dll'] = 'explicit launcher path, GS resources bundled'
    return result


def require_component_data_input(root: Path):
    if any(path.is_symlink() for path in (root, *root.parents)) or not root.is_dir():
        fail('--game-data requires a real imported component directory without symlink ancestors; use build_component_data.py')
    if any(p.suffix.casefold() in RETIRED_DISC_SUFFIXES for p in root.iterdir()):
        fail('PAK/ISO cannot be bundled as game data; import with build_component_data.py')
    if not (root / COMPONENT_LAYOUT).is_file():
        fail('--game-data requires disc.at1layout; import with build_component_data.py')
    contained(root, COMPONENT_LAYOUT)


def validate_component_data_dir(root: Path, project: Path) -> dict:
    """Delegate format admission to the exact importer included in this source."""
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
        for path in COMPONENT_TOOLS[1:]:
            load(Path(path).stem, path)
        return load('_at1_package_game_data_validator', COMPONENT_BUILDER).validate_component_data_dir(
            root, plan_stream=True, plan_rpk=True)
    finally:
        for name, old in previous.items():
            if old is None:
                sys.modules.pop(name, None)
            else:
                sys.modules[name] = old


def input_profile_dependency(source_bytes):
    # Known current import/load shapes, not arbitrary Python dependency analysis.
    # Historical self-contained consumers retain their original SOURCE closure.
    # Archived byte hashes are verified separately; this is not authentication.
    try:
        tree = ast.parse(source_bytes)
    except (SyntaxError, ValueError):
        return False
    for node in ast.walk(tree):
        if isinstance(node, ast.ImportFrom) and node.module == 'input_source_profiles':
            return True
        if isinstance(node, ast.Import) and any(a.name == 'input_source_profiles' for a in node.names):
            return True
        if (isinstance(node, ast.Call) and isinstance(node.func, ast.Attribute)
                and node.func.attr == 'with_name' and len(node.args) == 1
                and isinstance(node.args[0], ast.Constant) and node.args[0].value == 'input_source_profiles.py'):
            return True
    return False


def valid_positive_binding(value):
    return (isinstance(value, dict) and set(value) == {'size', 'sha256'}
            and type(value['size']) is int and value['size'] > 0
            and isinstance(value['sha256'], str) and SHA.fullmatch(value['sha256']) is not None)


def component_launcher_record(record):
    return (isinstance(record, dict) and record.get('magic') == COMPONENT_LAUNCHER_MAGIC
            and record.get('requires') == COMPONENT_BOOT_FILES)


def _installed_format_helper(path):
    # Use the verifier's own pinned format parser, never execute bundled code.
    name = Path(path).stem
    spec = importlib.util.spec_from_file_location('_at1_package_' + name, Path(__file__).with_name(name + '.py'))
    if spec is None or spec.loader is None:
        fail('missing installed component format parser: ' + path)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def installed_stream_helper():
    return _installed_format_helper(STREAM_TOOL)


def installed_rpk_helper():
    return _installed_format_helper(RPK_TOOL)


def component_disc_identity():
    disc = _installed_format_helper('tools/build_game_data.py')
    return disc.ISO_BYTES, disc.ISO_SHA256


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


def add_component_data(payload: Payload, provenance: dict, root: Path, project: Path, elf_sha256: str,
                       runtime_source: Path):
    record = validate_component_data_dir(root, project)
    streams, rpk = installed_stream_helper(), installed_rpk_helper()
    logical = record.get('logical_bytes')
    rows = record.get('files')
    if (type(record.get('schema')) is not int or record['schema'] != 2
            or type(logical) is not int or logical <= 0 or logical % 2048
            or not isinstance(rows, list)
            or not (3 <= len(rows) <= COMPONENT_MAX_ROWS + 2 + streams.COUNT + rpk.COUNT)):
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
            or sources['boot.elf']['sha256'] != elf_sha256):
        fail('game-data boot ELF/runtime source mismatch')
    with contained(root, COMPONENT_LAYOUT).open('rb') as stream:
        if stream.read(9) != b'AT1LAY01\n':
            fail('game-data layout magic mismatch')
    slices = {}
    bound = verified_source_files(provenance['runtime_source'])
    layout_source = runtime_native_path('at1_game_data_layout.cpp')
    layout_code = contained(runtime_source, layout_source).read_bytes()
    for plan_key, label, helper, bank_type, physical_path, reader, consumer in (
        ('stream_plan', 'STREAM.AFS', streams, streams.InstalledStream, streams.COMPONENT_PATH,
         STREAM_RUNTIME, b'installed_stream::Bank<'),
        ('rpk_plan', 'RPK.BIN', rpk, rpk.InstalledRpk, rpk.PHYSICAL_PATH, RPK_RUNTIME, b'installed_rpk::Bank<'),
    ):
        component = helper.COMPONENT_PATH
        prefix = physical_path + '/'
        archive_binding = {'size': helper.ARCHIVE_BYTES, 'sha256': helper.ARCHIVE_SHA256}
        plan = record.get(plan_key)
        if plan is not None or any(name.startswith(prefix) for name in sources):
            if (reader not in bound or digest(contained(runtime_source, reader)) != bound[reader]
                    or consumer not in layout_code):
                fail(f'game-data split {label} requires a bound installed runtime consumer: {reader}')
        if plan is not None:
            compat, split = plan
            bank = bank_type(compat)
            archive = contained(root, component)
            if sources.pop(component, None) != archive_binding:
                fail(f'game-data {label} source does not match the installed profile')
            physical = {row['path']: row for row in split['files']}
            if len(physical) != len(split['files']) or set(physical) != set(bank.files):
                fail(f'game-data {label} split producer inventory mismatch')
            for offset, size, name in bank.members:
                expected = physical[name]
                if expected['size'] != size or expected['offset'] != offset or not SHA.fullmatch(expected['sha256']):
                    fail(f'game-data {label} split producer member binding mismatch: {name}')
                slices[prefix + name] = ComponentSlice(archive, offset, size, expected['sha256'])
                sources[prefix + name] = {'size': size, 'sha256': expected['sha256']}
            slices[prefix + helper.COMPAT_FILE] = compat
            sources[prefix + helper.COMPAT_FILE] = {'size': len(compat), 'sha256': hashlib.sha256(compat).hexdigest()}
        # A synthetic fixture may have a logical RPK.BIN unrelated to retail.
        if component in sources and (helper is streams or elf_sha256 == rpk.ELF_SHA256
                                     or sources[component] == archive_binding):
            fail(f'game-data {label} could not be converted to the supported split layout')
    for name in sources:
        if PurePosixPath(name).suffix.casefold() in RETIRED_DISC_SUFFIXES:
            fail('retired PAK/ISO game-data payload: ' + name)
        target = 'game-data/' + name
        if name in slices:
            payload.add(target, slices[name])
        else:
            payload.file(root, name, target)
        if payload.inventory[target] != sources[name]:
            fail('game-data payload changed after producer validation: ' + name)
    provenance['game_data'] = {'format': COMPONENT_FORMAT, 'logical_bytes': logical,
        'files': {'game-data/' + name: row for name, row in sources.items()},
        'producer_sources': {name: binding(contained(project, name)) for name in COMPONENT_TOOLS}}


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


def add_texture_localization(payload,provenance,args,native,canonical):
    root=getattr(args,'texture_localization',None)
    if root is None:return
    if not args.player or native.get('elf_sha256')!=RESOURCE_ELF_SHA or getattr(args,'renderer',None) not in (None,'native'):
        fail('--texture-localization requires exact-retail native PLAYER')
    if any(native.get('canonical_native_sources',{}).get(n)!=canonical.get(n) or n not in canonical for n in HD_NATIVE_SOURCES):
        fail('texture localization native HD producer source binding missing')
    path=contained(root,'texture-localization.json')
    doc=texture_locale_manifest(path.read_bytes())
    payload.file(root,'texture-localization.json',TEXTURE_LOCALE_MANIFEST)
    files={TEXTURE_LOCALE_MANIFEST:binding(path)}
    for row in doc['textures']:
        path=contained(root,row['path']);check_binding(path,{k:row[k] for k in ('size','sha256')},'localized texture')
        with path.open('rb') as f:header=f.read(128)
        if len(header)!=128 or header[:4]!=b'DDS ' or struct.unpack_from('<I',header,4)[0]!=124 or struct.unpack_from('<II',header,12)!=(row['height'],row['width']):
            fail('localized texture DDS header/dimensions')
        name='localization/ru-opening/'+row['path'];payload.file(root,row['path'],name);files[name]=binding(path)
    paths=list(root.rglob('*'))
    if any(p.is_symlink() for p in paths):fail('texture localization symlink refused')
    actual={p.relative_to(root).as_posix() for p in paths if p.is_file()}
    if actual!={'texture-localization.json',*(row['path'] for row in doc['textures'])}:
        fail('texture localization directory inventory mismatch')
    provenance['texture_localization']={'format':'at1-texture-localization-v1','locale':'ru',
        'elf_sha256':RESOURCE_ELF_SHA,'files':files,'coverage_verified':False}


def bundled_art_inventory(raw, dds_format):
    if not 1 <= len(raw) <= BUNDLED_ART_MANIFEST_LIMIT:
        fail('bundled HD art manifest size bound')
    doc = decode_json(raw, BUNDLED_ART_MANIFEST)
    rows = doc.get('entries')
    if doc.get('format') != BUNDLED_ART_FORMAT or not isinstance(rows, list) or not 1 <= len(rows) <= 4096:
        fail('bundled HD art format/inventory')
    inventory = {}
    for row in rows:
        if not isinstance(row, dict) or not isinstance(row.get('key'), str):
            fail('bundled HD art key missing')
        filename = row['key'] + '.dds'
        if dds_format.parse_name(filename)['lookup_name'] != row['key']:
            fail('bundled HD art alias: ' + filename)
        relative = 'replacements/' + filename
        size, digest_hex = row.get('size'), row.get('sha256')
        if (row.get('path') != relative or relative in inventory or not isinstance(size, list) or len(size) != 2
                or any(type(n) is not int or not 1 <= n <= 8192 for n in size)
                or not isinstance(digest_hex, str) or not SHA.fullmatch(digest_hex)):
            fail('bundled HD art path, digest or dimensions: ' + filename)
        width, height = size
        dds_bytes = 128 + ((width + 3) // 4) * ((height + 3) // 4) * 16
        inventory[relative] = ({'size': dds_bytes, 'sha256': digest_hex}, (width, height))
    if sum(binding['size'] for binding, _ in inventory.values()) > 512 << 20:
        fail('bundled HD art total byte bound')
    return inventory


def validate_bundled_dds(header, size, dimensions, dds_format):
    dds = dds_format.read_dds(header, size)
    if dds['fourcc'] != 'DXT5' or (dds['width'], dds['height']) != dimensions or dds['mip_levels'] != 1:
        fail('bundled HD art accepts single-level BC3 with manifest dimensions')


def add_bundled_art(payload, provenance, root):
    path = contained(root, 'manifest.json')
    with path.open('rb') as stream:
        raw = stream.read(BUNDLED_ART_MANIFEST_LIMIT + 1)
    dds_format = _installed_format_helper(BUNDLED_ART_TOOL)
    inventory = bundled_art_inventory(raw, dds_format)
    replacements = root / 'replacements'
    expected = {root / name for name in inventory}
    if replacements.is_symlink() or not replacements.is_dir() or set(replacements.iterdir()) != expected:
        fail('bundled HD art replacement inventory mismatch')
    payload.add(BUNDLED_ART_MANIFEST, raw)
    files = {BUNDLED_ART_MANIFEST: payload.inventory[BUNDLED_ART_MANIFEST]}
    for relative, (expected_binding, dimensions) in inventory.items():
        path = contained(root, relative)
        with path.open('rb') as stream:
            validate_bundled_dds(stream.read(128), path.stat().st_size, dimensions, dds_format)
        member = BUNDLED_ART_DIR + '/' + relative
        payload.file(root, relative, member)
        if payload.inventory[member] != expected_binding:
            fail('bundled HD art content/receipt drift: ' + relative)
        files[member] = payload.inventory[member]
    provenance['bundled_art'] = {'format': BUNDLED_ART_FORMAT, 'files': files}


def verify_bundled_art(archive, manifest, names, launcher):
    record = manifest['provenance'].get('bundled_art')
    prefix = BUNDLED_ART_DIR + '/'
    members = {name for name in names if name.casefold() == BUNDLED_ART_DIR.casefold()
               or name.casefold().startswith(prefix.casefold())}
    if record is None and not members:
        return
    if (manifest['kind'] != 'player' or launcher.get('textures') != BUNDLED_ART_DIR or launcher.get('renderer') != 'native'
            or manifest['provenance'].get('accepted_elf_sha256') != RESOURCE_ELF_SHA
            or 'native_hd' not in manifest['provenance'] or BUNDLED_ART_MANIFEST not in members):
        fail('bundled HD art requires a native retail PLAYER with relative defaults')
    dds_format = _installed_format_helper(BUNDLED_ART_TOOL)
    with archive.open(BUNDLED_ART_MANIFEST) as stream:
        inventory = bundled_art_inventory(stream.read(BUNDLED_ART_MANIFEST_LIMIT + 1), dds_format)
    if members != {BUNDLED_ART_MANIFEST, *(prefix + path for path in inventory)}:
        fail('bundled HD art archive inventory mismatch')
    files = {name: manifest['files'][name] for name in members}
    if record != {'format': BUNDLED_ART_FORMAT, 'files': files}:
        fail('bundled HD art manifest/provenance mismatch')
    for relative, (expected_binding, dimensions) in inventory.items():
        member = prefix + relative
        if files[member] != expected_binding:
            fail('bundled HD art archive content/receipt drift: ' + relative)
        with archive.open(member) as stream:
            validate_bundled_dds(stream.read(128), archive.getinfo(member).file_size, dimensions, dds_format)


def prepare(args):
    native_only = getattr(args, 'native_only', False)
    embedded = getattr(args, 'embedded_player', False)
    if embedded and (not args.player or not native_only or getattr(args, 'launcher_build', None) is not None):
        fail('--embedded-player requires native-only PLAYER without --launcher-build')
    if type(native_only) is not bool:
        fail('native-only must be boolean')
    if native_only:
        if getattr(args, 'renderer', None) not in (None, 'native'):
            fail('native-only conflicts with external renderer')
        if any(getattr(args, key, None) is not None for key in ('gs_source', 'gs_binding', 'gs_build')):
            fail('native-only does not accept external GS inputs')
    ru_requested = validate_ru_options(args)
    bundled_art = getattr(args, 'bundled_art', None)
    if bundled_art is not None:
        if not args.player or args.textures is not None or getattr(args, 'renderer', None) not in (None, 'native'):
            fail('--bundled-art requires native PLAYER without --textures override')
        bundled_art = bundled_art.absolute()
        if not bundled_art.is_dir() or any(p.is_symlink() for p in (bundled_art, *bundled_art.parents)):
            fail('--bundled-art requires a real non-symlink directory')
    textures = BUNDLED_ART_DIR if bundled_art is not None else args.textures
    native_resources = getattr(args, 'native_resources', None)
    resource_layout = getattr(args, 'native_resources_layout', 'blob')
    if resource_layout not in ('blob','directory') or (resource_layout=='directory' and (native_resources is None or not args.player)):
        fail('directory resource layout requires PLAYER --native-resources')
    if native_resources is not None and not args.player:
        fail('--native-resources is PLAYER-only; original fonts never enter SOURCE')
    if getattr(args,'texture_localization',None) is not None and not args.player:
        fail('--texture-localization is PLAYER-only')
    game_data = getattr(args, 'game_data', None)
    component_data = game_data is not None
    loose = getattr(args, 'loose_resources', None)
    if loose is not None and not (args.player and component_data):
        fail('--loose-resources requires a component PLAYER')
    if component_data:
        if not args.player or getattr(args, 'renderer', None) not in (None, 'native'):
            fail('--game-data is native PLAYER-only')
        require_component_data_input(game_data)
    payload = Payload()
    runtime = source_identity(args.runtime_source, args.runtime_binding, args.project)
    gs = {} if native_only else source_identity(args.gs_source, args.gs_binding, args.project)
    gs_api = gs_receipt = None
    gr, all_gs = {}, set()
    native_receipt = contained(args.runtime_build, 'build-receipt.json') if args.player else None
    native = load_json(native_receipt) if args.player else {}
    if embedded and (native.get('entrypoint') != EMBEDDED_PLAYER_ENTRY
                     or not component_launcher_record(native.get('entrypoint_game_data'))):
        fail('--embedded-player requires an embedded Windows startup receipt with component data support')
    if not embedded and 'entrypoint' in native:
        fail('embedded Windows build requires --embedded-player')
    ui_modules = native.get('ui_text_hooks', {}).get('staged_module_sources', {})
    canonical_sources = validate_native_sources(args, runtime, ru_requested, 'name_text_hooks' in native,
        isinstance(ui_modules, dict) and any(runtime_native_path(n) in ui_modules for n in SYSTEM_NATIVE_FILES),
        'texture_label_hooks' in native, component_data=component_data)
    if args.player:
        for public in build_helper().host_support_sources(args.runtime_source, verified_source_files(runtime),
                                                         native.get('canonical_native_sources', {})):
            if native.get('canonical_native_sources', {}).get(public) != canonical_sources.get(public) or public not in canonical_sources:
                fail('host support producer/source inventory mismatch: ' + public)
    for stem in ('at1_widescreen', 'at1_fastboot', 'at1_pointer', 'at1_pointer_runtime',
                 'at1_crafting_pointer', 'at1_dialogue_pointer', 'at1_desktop_pointer', 'at1_recipe_pointer'):
        paths = [('native/' + stem + ext, 'runtime/' + sub + '/' + stem + ext)
                 for ext, sub in (('.hpp', 'include'), ('.cpp', 'src'))]
        if any((args.runtime_source / staged).exists() for _, staged in paths):
            for public, staged in paths:
                if digest(contained(args.project, public)) != digest(contained(args.runtime_source, staged)):
                    fail('canonical native/runtime source mismatch: ' + public)
    if not native_only:
        runtime_api = contained(args.runtime_source, 'runtime/src/gs/pcsx2gs_api.h')
        gs_api = contained(args.gs_source, GS_ROOT + 'pcsx2-gs/include/pcsx2gs_api.h')
        if digest(runtime_api) != digest(gs_api):
            fail('runtime/GS API header mismatch')
    provenance: dict = {'runtime_source': runtime, 'producer_receipts': {},
                  'canonical_native_sources': canonical_sources}
    if not args.player and ('native/' + COMPONENT_NATIVE_FILES[0] in canonical_sources
                            or (args.project / COMPONENT_BUILDER).is_file()):
        tools = component_tool_closure(lambda n: contained(args.project, n).read_bytes(),
            lambda n: (args.project / n).exists() or (args.project / n).is_symlink(),
            {n for n in SPLIT_NATIVE_FILES if 'native/' + n in canonical_sources})
        provenance['component_data_tools'] = {n: binding(contained(args.project, n)) for n in tools}
    if not native_only:
        provenance['gs_source'] = gs
    if not args.player and (args.project/'tools/instrument_ui_text_units.py').exists():
        builder = build_helper()
        provenance['ui_source_profile'] = {
            'profile': builder.ui_source_profile(args.project),
            'sources': {name: binding(contained(args.project,name)) for name in
                        (builder.UI_PROFILE_SOURCE,builder.UI_PROFILE_VALIDATOR)}}
    if any('native/'+n in canonical_sources for n in SLICE_NATIVE_FILES):
        provenance['resource_manifest'] = build_helper().resource_manifest_binding(args.project)
        selected = ('config/native-resource-package.json',) if (args.project/'config/native-resource-package.json').exists() else ()
        provenance['native_slice_tools'] = {n: binding(contained(args.project,n)) for n in (*slice_source_tools(
            contained(args.project, 'tools/asset_registry.py').read_bytes(),
            contained(args.project, 'tools/artonelico_resources.py').read_bytes(),
            contained(args.project, 'tools/instrument_resource_units.py').read_bytes(),
            lambda name: contained(args.project, name).read_bytes()),
            *edited_resource_tools(provenance['resource_manifest']['package']), *selected)}
    if any('native/' + n in canonical_sources for n in TEXTURE_LABEL_NATIVE_FILES
           if n not in build_helper().HOST_SUPPORT_HEADERS):
        provenance['texture_label_source_files'] = build_helper().texture_label_source_files(args.project)
    if embedded:
        provenance['entrypoint'] = EMBEDDED_PLAYER_ENTRY
    elif any((args.project / name).exists() or (args.project / name).is_symlink() for name in FRONTEND_FILES):
        provenance['frontend_sources'] = {name: binding(contained(args.project, name)) for name in FRONTEND_FILES}
    cursor_files = CURSOR_FILES if 'host/at1_cursor.hpp' in verified_source_files(runtime) else ()
    if cursor_files:
        provenance['cursor_assets'] = {name: binding(contained(args.project, name)) for name in cursor_files}
        if not args.player:
            for name in (*cursor_files, 'assets/cursors/at1-crystal.svg'):
                payload.file(args.project, name)
            contained(args.project, 'tools/build_input_cursor.py')
    source_bindings = [('runtime_binding', args.runtime_binding)]
    if not native_only:
        source_bindings.append(('gs_binding', args.gs_binding))
    for label, path in source_bindings:
        provenance[label] = binding(path)
    validate_fonts(args.project, payload)
    validate_defaults(args.project)
    provenance['canonical_launcher_defaults'] = binding(contained(args.project, 'config/launcher-defaults.ini'))
    renderer = 'native' if native_only or component_data or bundled_art is not None else getattr(args, 'renderer', None)
    for name in READER_FILES:
        if name == 'config/launcher-defaults.ini' and args.player and (textures is not None or renderer is not None):
            payload.add(name, player_defaults(args.project, textures, renderer))
            provenance['personalized_ini_keys'] = ['textures'] if textures is not None else []
            if textures is not None or renderer is not None:
                provenance['personalized_ini_keys'].append('renderer')
        else:
            payload.file(args.project, name)
    if PC_SETTINGS_TEXT_HEADER in canonical_sources:
        for name in PC_SETTINGS_TEXT_SAMPLE, PC_SETTINGS_TEXT_GUIDE, 'localization/README.md':
            payload.file(args.project, name)
    add_notices(payload, args)
    if args.player:
        launcher = {}
        if not embedded:
            launcher_receipt = contained(args.launcher_build, 'launcher-build.json')
            launcher = load_json(launcher_receipt)
        if not native_only:
            gs_receipt = contained(args.gs_build, 'build-receipt.json')
            gr = load_json(gs_receipt)
        if native.get('platform') != 'windows-x64' or native.get('runtime_revision') != runtime['revision'] or native.get('runtime_source') != runtime:
            fail('runtime receipt/source mismatch')
        if not native_only:
            assert gs_api is not None
            if (gr.get('source_revision') != gs['revision'] or gr.get('source_binding') != gs
                    or gr.get('crt_linkage') != 'static' or gr.get('api_header_sha256') != digest(gs_api)):
                fail('GS receipt/source/static CRT/API mismatch')
        elf_hash = native.get('elf_sha256', '')
        if not isinstance(elf_hash, str) or not SHA.fullmatch(elf_hash):
            fail('invalid runtime ELF identity')
        if embedded and elf_hash != RESOURCE_ELF_SHA:
            fail('embedded Windows startup requires the exact retail ELF')
        if not embedded and (elf_hash != launcher.get('accepted_elf_sha256') or launcher.get('accepted_boot2') != 'SLPS_256.04'):
            fail('launcher/runtime source ELF mismatch')
        runtime_payload = {*RUNTIME_FILES, *cursor_files}
        receipt_payload(args.runtime_build, native, runtime_payload, runtime_payload)
        if cursor_files and native.get('cursor_assets') != provenance['cursor_assets']:
            fail('cursor producer/canonical asset binding mismatch')
        if not native_only:
            all_gs = {'pcsx2gs.dll', *GS_RESOURCES}
            resources = {p.relative_to(args.gs_build).as_posix() for p in (args.gs_build / 'resources').rglob('*') if p.is_file()}
            if resources != {n for n in gr.get('payload', {}) if n.startswith('resources/')}:
                fail('GS resource inventory drift')
            all_gs |= resources
            receipt_payload(args.gs_build, gr, all_gs, all_gs | {'pcsx2gs.pdb', 'pcsx2gs.map'})
        # The driver digest records how the binary was built. Editing the build
        # helper later does not change the already-bound source or payload.
        labels = build_helper().validate_texture_label_receipt(
            Path(native.get('generated', '')), args.runtime_source, native, args.project)
        if labels:
            provenance['texture_label_hooks'] = labels
            filename = build_helper().TEXTURE_LABEL_RECEIPT
            payload.file(Path(native['generated']), filename, 'diagnostics/build/' + filename)
        if any('native/'+n in canonical_sources for n in SLICE_NATIVE_FILES):
            spec = importlib.util.spec_from_file_location('_at1_export_builder', Path(__file__).with_name('build_windows.py'))
            builder = importlib.util.module_from_spec(spec)
            spec.loader.exec_module(builder)
            slices = builder.validate_slice_receipts(Path(native.get('generated', '')), args.runtime_source, native, args.project)
            if not slices or slices!=native.get('native_slices'):
                fail('native slices producer/generated binding mismatch')
            if native.get('resource_manifest') != provenance['resource_manifest']:
                fail('native resource manifest producer binding mismatch')
            if any(native.get('canonical_native_sources', {}).get('native/'+n)!=canonical_sources['native/'+n]
                   for n in SLICE_NATIVE_FILES if 'native/'+n in canonical_sources):
                fail('native slices canonical producer mismatch')
            provenance['native_slices'] = slices
            for mode, filename in SLICE_RECEIPTS.items():
                payload.file(Path(native['generated']), filename, 'diagnostics/build/'+filename)
        if HD_SAMPLING_SOURCE in canonical_sources:
            expected_hd = {'environment': 'PS2_NATIVE_TEXTURES', 'backend': 'native-wgpu',
                           'source_files': {name: canonical_sources[name]
                                            for name in (*HD_NATIVE_SOURCES, HD_SAMPLING_SOURCE)}}
            if native.get('native_hd') != expected_hd:
                fail('native HD producer receipt/source mismatch')
            provenance['native_hd'] = expected_hd
        if bundled_art is not None:
            if elf_hash != RESOURCE_ELF_SHA or 'native_hd' not in provenance:
                fail('--bundled-art requires a native HD runtime and the exact retail ELF')
            add_bundled_art(payload, provenance, bundled_art)
        if 'name_text_hooks' in native:
            provenance['name_text_hooks'] = validate_name_hooks(args, native, runtime, canonical_sources)
        if 'battle_pointer_hooks' in native:
            hooks = native['battle_pointer_hooks']
            if not isinstance(hooks, dict) or not {'pointer_hooks', 'dialogue_pointer_hooks'} <= native.keys():
                fail('battle pointer requires unified desktop producer')
            expected = {runtime_native_path(n): canonical_sources.get('native/' + n) for n in BATTLE_NATIVE_FILES}
            if None in expected.values() or hooks.get('staged_module_sources') != expected:
                fail('battle pointer canonical/runtime producer mismatch')
            setters = hooks.get('setter_sources', {})
            if set(setters) != {'runtime/src/kernel.cpp', 'runtime/include/ps2/battle_pointer_setter.hpp'}:
                fail('battle pointer setter source inventory mismatch')
            for name, source in setters.items():
                check_binding(contained(args.runtime_source, name), source, 'battle pointer setter')
            provenance['battle_pointer_hooks'] = {'staged_module_sources': expected, 'setter_sources': setters}
        for mode in ('text', 'ui_text', 'widescreen', 'fastboot', 'dialogue_pointer', 'pointer', 'recipe_pointer', 'menu_keyboard', 'battle_pointer'):
            if mode + '_hooks' in native:
                validate_project_binding(args.project, native[mode + '_hooks']['script'], 'tools/instrument_' + mode + '_units.py')
        if 'ui_text_hooks' in native:
            ui_profile = build_helper().validate_ui_profile_receipt(Path(native.get('generated', '')), native, args.project)
            if ui_profile != native.get('ui_source_profile'):
                fail('UI source profile producer binding mismatch')
            provenance['ui_source_profile'] = ui_profile
            record = load_json(Path(native['generated']) / 'at1-ui-instrumentation.json')
            system = system_hook_sources(native['ui_text_hooks'], record, canonical_sources, verified_source_files(runtime))
            if system:
                if any(native.get('canonical_native_sources', {}).get('native/' + n) != canonical_sources['native/' + n]
                       for n in SYSTEM_NATIVE_FILES):
                    fail('System UI canonical producer source mismatch')
                provenance['system_menu_hooks'] = {'staged_module_sources': system}
            payload.file(Path(native['generated']), 'at1-ui-instrumentation.json', 'diagnostics/build/at1-ui-instrumentation.json')
        sources = native.get('entrypoint_source_files') if embedded else launcher.get('source_files', {})
        required_sources = EMBEDDED_ENTRY_SOURCES if embedded else {'native/port_launcher.cpp', 'tools/build_launcher.py'}
        if not isinstance(sources, dict) or not required_sources <= set(sources):
            fail('public startup source inventory incomplete')
        if 'frontend_sources' in provenance and not set(FRONTEND_FILES) <= set(sources):
            fail('launcher frontend source inventory incomplete')
        settings_sha = canonical_sources.get('native/at1_player_settings.hpp')
        if settings_sha is not None and (sources.get('native/at1_player_settings.hpp') != settings_sha
                or native.get('canonical_native_sources', {}).get('native/at1_player_settings.hpp') != settings_sha):
            fail('in-game settings producer/source inventory mismatch')
        for name, expected in sources.items():
            if digest(contained(args.project, name)) != expected:
                fail('launcher source binding drift: ' + name)
        for name in (*RUNTIME_FILES, *cursor_files):
            payload.file(args.runtime_build, name)
        if not embedded:
            artifact = launcher.get('artifact', {})
            if (not isinstance(artifact, dict) or artifact.get('name') != 'ArTonelicoLauncher.exe'
                    or artifact.get('machine') != 'x64'):
                fail('launcher artifact identity mismatch')
            check_binding(contained(args.launcher_build, 'ArTonelicoLauncher.exe'),
                          {'size': artifact.get('bytes'), 'sha256': artifact.get('sha256')}, 'root launcher')
            payload.file(args.launcher_build, 'ArTonelicoLauncher.exe')
        if not native_only:
            for name in sorted(all_gs):
                payload.file(args.gs_build, name, 'gs/' + name)
        producers = [('runtime', native_receipt)]
        if not embedded:
            producers.append(('launcher', launcher_receipt))
        if not native_only:
            assert gs_receipt is not None
            producers.append(('gs', gs_receipt))
        for label, path in producers:
            provenance['producer_receipts'][label] = binding(path)
        provenance['accepted_elf_sha256'] = native['elf_sha256']
        add_texture_localization(payload,provenance,args,native,canonical_sources)
        if native_resources is not None:
            selected = provenance.get('resource_manifest', {}).get('package', {})
            if native['elf_sha256']!=selected.get('elf_sha256') or 'native_slices' not in provenance:
                fail('native resource package requires verified manifest/native slice producer')
            blob = contained(native_resources, 'fonts.at1res')
            blob_binding = {'size': selected['blob_bytes'], 'sha256': selected['blob_sha256']}
            check_binding(blob, blob_binding, 'selected native resource blob')
            resource = {'format': 'at1-native-resources-v1', 'elf_sha256': selected['elf_sha256'],
                'blob': blob_binding, 'producer': binding(contained(args.project, resource_producer_tool(selected)))}
            if resource_layout == 'directory':
                # Capture once after bounded stat; split rechecks exact selected hash.
                helper=resource_directory_helper()
                if not 128 <= selected['blob_bytes'] <= helper.MAX_BYTES:
                    fail('native resource directory blob bounds')
                with blob.open('rb') as stream: data=stream.read(selected['blob_bytes']+1)
                if len(data)!=selected['blob_bytes']:
                    fail('native resource directory changed read')
                rows=helper.split_bytes(data,selected['blob_sha256'])
                layout_tools={n:binding(contained(args.project,n)) for n in RESOURCE_DIRECTORY_TOOLS}
                for name,value in layout_tools.items():
                    if value!=binding(Path(__file__).with_name(Path(name).name)):
                        fail('native resource directory exporter helper drift: '+name)
                resource.update(format=RESOURCE_DIRECTORY_FORMAT,layout_tools=layout_tools)
                for name,value in rows: payload.add('game-data/fonts.at1res/'+name,value)
                resource['files']={n:payload.inventory[n] for n in payload.inventory if n.startswith('game-data/fonts.at1res/')}
            else:
                payload.file(native_resources, 'fonts.at1res', 'game-data/fonts.at1res')
            provenance['native_resources'] = resource
        component_runtime = 'native/' + COMPONENT_NATIVE_FILES[0] in canonical_sources
        if component_runtime or 'game_data' in launcher or embedded:
            entry_game_data = native.get('entrypoint_game_data') if embedded else launcher.get('game_data')
            if (not component_launcher_record(entry_game_data)
                    or COMPONENT_LAYOUT.encode() not in contained(args.project, 'native/port_launcher.cpp').read_bytes()):
                fail('component game-data launcher producer support missing')
        refuse_retired_pak_sources(native.get('canonical_native_sources', {}))
        if component_runtime:
            expected_data = {'native/' + n: canonical_sources['native/' + n] for n in COMPONENT_NATIVE_FILES}
            for name in ('native/' + n for n in SPLIT_NATIVE_FILES):
                if name in canonical_sources:
                    expected_data[name] = canonical_sources[name]
            missing = [n for n, value in expected_data.items() if native.get('canonical_native_sources', {}).get(n) != value]
            if missing:
                fail('native game-data producer/source support missing: ' + ', '.join(missing))
        if component_data:
            add_component_data(payload, provenance, game_data, args.project, native['elf_sha256'], args.runtime_source)
        if loose is not None:
            if native['elf_sha256'] != RESOURCE_ELF_SHA or 'native_slices' not in provenance:
                fail('loose resources require the retail resource hook')
            payload.tree(loose, LOOSE_PREFIX[:-1])
            provenance['loose_resources'] = loose_inventory(payload.inventory)
        provenance['project_build_inputs'] = {'build_driver': {k: native['build_driver'][k] for k in ('size', 'sha256')},
                                              'launcher_sources': sources}
        if ru_requested:
            for key, name, magic, limit in RU_PACKAGES:
                payload.add(name, ru_package(getattr(args, key), magic, limit))
            provenance['ru_player_packages'] = {name: payload.inventory[name] for _, name, *_ in RU_PACKAGES}
            if getattr(args, 'ru_opening_edits', None) is not None:
                path = args.ru_opening_edits.absolute()
                if any(p.is_symlink() for p in (path, *path.parents)) or not path.is_file():
                    fail('RU opening edits must be a regular non-symlink file')
                with path.open('rb') as stream:
                    content = stream.read(RU_OPENING_EDITS_LIMIT + 1)
                validate_ru_opening_edits(content, payload.inventory[RU_PACKAGES[0][1]]['sha256'])
                payload.add(RU_OPENING_EDITS, content)
                payload.file(args.project, RU_OPENING_EDITS_DOC)
                provenance['ru_opening_edits'] = payload.inventory[RU_OPENING_EDITS]
        if getattr(args, 'native_labels_package', None) is not None:
            if not labels:
                fail('native labels package requires texture_label_hooks producer')
            path = native_labels_package(args.native_labels_package)
            payload.add(TEXTURE_LABEL_PACKAGE, path)
            provenance['native_labels_package'] = {
                'format': 'at1-native-label-package-v1', 'file': payload.inventory[TEXTURE_LABEL_PACKAGE],
                'producer': labels['source_files']['tools/build_native_labels.py']}
        if getattr(args, 'ru_battle_text', None) is not None:
            parser_sha = canonical_sources.get(RU_BATTLE_TEXT_HEADER)
            if not parser_sha or sources.get(RU_BATTLE_TEXT_HEADER) != parser_sha:
                fail('RU battle text requires a bound runtime and launcher parser')
            path = args.ru_battle_text.absolute()
            if any(p.is_symlink() for p in (path, *path.parents)) or not path.is_file():
                fail('RU battle text must be a regular non-symlink file')
            with path.open('rb') as stream:
                content = stream.read(RU_BATTLE_TEXT_LIMIT + 1)
            validate_ru_battle_text(content)
            payload.add(RU_BATTLE_TEXT, content)
            payload.file(args.project, RU_BATTLE_TEXT_DOC)
            provenance['ru_battle_text'] = payload.inventory[RU_BATTLE_TEXT]
        dependencies = inventory_dependencies(payload, args.gs_source)
    else:
        if any('native/' + n in canonical_sources for n in NAME_NATIVE_FILES):
            for name in name_source_tools(lambda name: contained(args.project, name).read_bytes()):
                contained(args.project, name)
        add_project_sources(payload, args.project, exclude={'config/gs-portable-source-binding.json'} if native_only else ())
        add_source_tree(payload, args.runtime_source, runtime, 'upstream/runtime')
        if not native_only:
            add_source_tree(payload, args.gs_source, gs, 'upstream/gs', gs=True)
        # The docs provide a direct CMake recipe for these patched trees: no .git,
        # absolute build workspace or network source checkout is needed to compile.
        payload.add('SOURCE-BUILD.md', ('# Standalone source build\n\nSee docs/portable-package.md, section "Сборка из SOURCE".\n'
                                       + ('Patched sources: upstream/runtime only; external GS is excluded.\n' if native_only else
                                          'Patched sources: upstream/runtime and upstream/gs.\n') +
                                       'No game C++, ELF, ISO, libps2game.a, .at1ru/.at1ui/.at1labels, source catalog or workbook is included.\n'
                                       'Import your own matching retail ISO or legacy AT1PAK01 offline with tools/build_component_data.py.\n'
                                       'Regenerate game code privately from the matching boot.elf. The runtime uses only imported component data.\n'
                                       'RU authoring requires your own disc and a separately supplied translation kit; see localization/RU_OPENING.md.\n').encode())
        dependencies = {'compile_time_only': ['Clang/llvm-mingw', *([] if native_only else ['MSVC + Windows SDK for GS']), 'CMake', 'Ninja',
                                               'Python 3.10+', 'SDL2 2.32.10 devel', 'wgpu-native v29.0.1.1 static'],
                        'original_game': 'matching boot.elf for code regeneration; import component data offline for runtime use',
                        'reproducibility': 'source/input provenance; not a bit-for-bit reproducible binary claim'}
    payload.add('NOTICES.md', (
        '# Distribution notices\n\n'
        'This is an unofficial native port. The supplied original ISO and external HD pack are never modified or copied.\n'
        + ('PLAYER includes explicitly imported native component data under game-data/.\n'
           if component_data else 'No disc data is included; supply an imported component directory to run the PLAYER.\n'
           if args.player else 'Original game data is not included in SOURCE.\n')
        + 'The PLAYER executable contains recompiled game code by design; SOURCE contains only port/open-source code.\n'
        + ('Open ArTonelico.exe. Display and language are configured in the in-game PC Settings menu.\n'
           if embedded else '')
        + ('Russian mode uses text-driven labels and the original artwork for bitmap-only UI.\n'
           if embedded and 'ru_battle_text' in provenance and 'texture_localization' not in provenance else '')
        + ('PLAYER includes opt-in Russian opening/basic UI packages with source-bound checks and embedded original source bytes; not a full translation.\n'
           if ru_requested else 'No Russian runtime packages are included in this archive.\n')
        + 'SOURCE excludes .at1ru/.at1ui packages, original source catalogs and generated game C++; RU authoring needs your own disc and a separate translation kit.\n'
        'Runtime: exoteric33/ps2-native-recomp; IPU attribution in licenses/runtime.\n'
        + ('External PCSX2 GS is not included; this is the native-only bundle.\n' if native_only else
           'GS: w1284603830/PS2Recomp-Fixer standalone PCSX2 GS, GPLv3; full bundled upstream GS source is in the matching SOURCE archive.\n'
           'PCSX2 and its vendored dependencies retain their individual license/copyright files in licenses/gs and upstream/gs (SOURCE).\n')
        + 'Bundled dialogue fonts: SIL OFL 1.1, original license/notices at assets/fonts (and gs/resources/fonts when bundled).\n'
        'A separately supplied native-label glyph atlas retains its own source-font attribution; it does not inherit the dialogue-font license.\n'
        'PLAYER additionally includes SDL2, LLVM/MinGW notices and wgpu licenses/dependency notices under licenses/.\n'
        'Windows system libraries and GPU drivers are OS prerequisites, not compiler/WSL dependencies.\n'
        'Distribute PLAYER together with its matching SOURCE archive; licenses do not grant rights to original game data.\n'
    ).encode())
    return payload, {'format': 'artonelico-port-package-v1', 'kind': 'player' if args.player else 'source',
                     **({'native_only': True} if native_only else {}),
                     'provenance': provenance, 'dependencies': dependencies, 'files': dict(sorted(payload.inventory.items())),
                     'game_launched': False, 'deck_proton_tested': False}


def archive_resource_package_split(archive, manifest, names):
    """Follow retained split evidence; do not impose today's TU on old bundles.

    PLAYER inventories are consistency evidence, not proof against someone
    rewriting every provenance record. SOURCE also retains the actual consumer.
    """
    public = 'native/at1_resource_package.cpp'
    staged = runtime_native_path('at1_resource_package.cpp')
    provenance = manifest['provenance']
    bound = verified_source_files(provenance['runtime_source'])
    if (public in provenance.get('canonical_native_sources', {}) or staged in bound or
            'upstream/runtime/' + staged in names):
        return True
    if manifest['kind'] == 'source':
        cmake = 'upstream/runtime/CMakeLists.txt'
        owner = 'upstream/runtime/runtime/src/at1_native_resources.cpp'
        return ((cmake in names and staged.encode() in archive.read(cmake)) or
                (owner in names and b'bool Package::load(' not in archive.read(owner)))
    record = provenance.get('native_slices', {})
    hook = record.get('resource', {}) if isinstance(record, dict) else {}
    adapters = hook.get('adapter_sources', {}) if isinstance(hook, dict) else {}
    if isinstance(adapters, dict) and public in adapters:
        return True
    receipt = 'diagnostics/build/' + SLICE_RECEIPTS['resource']
    if receipt in names:
        transform = json.loads(archive.read(receipt))
        adapters = transform.get('adapter_sources', {}) if isinstance(transform, dict) else {}
        return isinstance(adapters, dict) and public in adapters
    return False


def archive_audio_codec_split(archive, manifest, names):
    """Historical packages keep their self-contained codec; retained evidence wins."""
    name = 'at1_audio_codec.hpp'
    public, staged = 'native/' + name, runtime_native_path(name)
    provenance = manifest['provenance']
    if (public in provenance.get('canonical_native_sources', {}) or
        staged in verified_source_files(provenance['runtime_source']) or
        'upstream/runtime/' + staged in names):
        return True
    if manifest['kind'] == 'source':
        owner = 'upstream/runtime/runtime/src/at1_native_music.cpp'
        return owner in names and build_helper().includes_native_header(archive.read(owner), name)
    record = provenance.get('native_slices', {})
    hook = record.get('audio', {}) if isinstance(record, dict) else {}
    adapters = hook.get('adapter_sources', {}) if isinstance(hook, dict) else {}
    if isinstance(adapters, dict) and public in adapters:
        return True
    receipt = 'diagnostics/build/' + SLICE_RECEIPTS['audio']
    if receipt in names:
        transform = json.loads(archive.read(receipt))
        adapters = transform.get('adapter_sources', {}) if isinstance(transform, dict) else {}
        return isinstance(adapters, dict) and public in adapters
    return False


def archive_resource_file_split(archive, manifest, names):
    """Require the transport pair only when retained consumers declare it."""
    provenance = manifest['provenance']
    canonical = provenance.get('canonical_native_sources', {})
    bound = verified_source_files(provenance['runtime_source'])
    for suffix in ('.hpp', '.cpp'):
        name = 'at1_resource_file' + suffix
        if ('native/' + name in canonical or runtime_native_path(name) in bound or
                'upstream/runtime/' + runtime_native_path(name) in names):
            return True
    if manifest['kind'] == 'source':
        cmake = 'upstream/runtime/CMakeLists.txt'
        owner = 'upstream/runtime/runtime/src/at1_native_resources.cpp'
        return ((cmake in names and b'runtime/src/at1_resource_file.cpp' in archive.read(cmake)) or
                (owner in names and (b'at1_resource_file.hpp' in archive.read(owner) or
                                    b'read_package_file(' in archive.read(owner))))
    record = provenance.get('native_slices', {})
    hook = record.get('resource', {}) if isinstance(record, dict) else {}
    maps = [hook.get('adapter_sources', {}) if isinstance(hook, dict) else {}]
    receipt = 'diagnostics/build/' + SLICE_RECEIPTS['resource']
    if receipt in names:
        maps.append(json.loads(archive.read(receipt)).get('adapter_sources', {}))
    return any(isinstance(adapters, dict) and any('native/at1_resource_file' + ext in adapters
               for ext in ('.hpp', '.cpp')) for adapters in maps)



def archive_slice_native_files(archive, manifest, names):
    """Follow archived HSE dependencies, not today's producer-only roster.

    SOURCE contains code, so a retained include prevents deletion of metadata
    from disguising a current consumer as legacy. PLAYER has no source code;
    its canonical/runtime and both producer records declare the dependency.
    These are consistency checks, not authentication of rewritten provenance.
    """
    name = 'at1_hse_source_adapter.hpp'
    public, staged = 'native/' + name, runtime_native_path(name)
    provenance = manifest['provenance']
    canonical = provenance.get('canonical_native_sources', {})
    bound = verified_source_files(provenance['runtime_source'])
    member = 'upstream/runtime/' + staged
    owner = 'upstream/runtime/runtime/include/at1_hse_owner_hooks.hpp'
    referenced = (public in canonical or staged in bound or member in names)
    if manifest['kind'] == 'source':
        referenced = referenced or (owner in names and
            build_helper().includes_native_header(archive.read(owner), name))
    else:
        record = provenance.get('native_slices', {})
        hook = record.get('resource', {}) if isinstance(record, dict) else {}
        adapters = hook.get('adapter_sources', {}) if isinstance(hook, dict) else {}
        referenced = referenced or (isinstance(adapters, dict) and public in adapters)
        receipt = 'diagnostics/build/' + SLICE_RECEIPTS['resource']
        if receipt in names:
            transform = json.loads(archive.read(receipt))
            adapters = transform.get('adapter_sources', {}) if isinstance(transform, dict) else {}
            referenced = referenced or (isinstance(adapters, dict) and public in adapters)
    split = archive_resource_package_split(archive, manifest, names)
    codec = archive_audio_codec_split(archive, manifest, names)
    file_split = archive_resource_file_split(archive, manifest, names)
    adapters = set()
    if manifest['kind'] == 'player':
        hook = provenance.get('native_slices', {}).get('resource', {})
        if isinstance(hook, dict) and isinstance(hook.get('adapter_sources'), dict):
            adapters.update(hook['adapter_sources'])
        receipt = 'diagnostics/build/' + SLICE_RECEIPTS['resource']
        if receipt in names:
            transform = json.loads(archive.read(receipt))
            if isinstance(transform.get('adapter_sources'), dict):
                adapters.update(transform['adapter_sources'])
    source_consumers = ('upstream/runtime/CMakeLists.txt', 'tools/instrument_resource_units.py')
    consumers = [archive.read(owner) for owner in source_consumers if owner in names]
    optional = {entry for group in SLICE_OPTIONAL_GROUPS if any(
        'native/' + n in canonical or 'native/' + n in names or runtime_native_path(n) in bound
        or 'upstream/runtime/' + runtime_native_path(n) in names or 'native/' + n in adapters
        or any(n.encode() in consumer for consumer in consumers) for n in group) for entry in group}
    return tuple(n for n in SLICE_NATIVE_FILES if (n != name or referenced) and
                 (n not in SLICE_OPTIONAL_FILES or n in optional) and
                 (n != 'at1_resource_package.cpp' or split) and
                 (n != 'at1_audio_codec.hpp' or codec) and
                 (n not in ('at1_resource_file.hpp','at1_resource_file.cpp') or file_split))


def verify_host_support(archive, manifest, names, required):
    builder = build_helper()
    canonical = manifest['provenance'].get('canonical_native_sources', {})
    bound = verified_source_files(manifest['provenance']['runtime_source'])
    for name, consumers in builder.HOST_SUPPORT_HEADERS.items():
        public, staged = 'native/' + name, 'runtime/include/' + name
        member = 'upstream/runtime/' + staged
        source_ref = manifest['kind'] == 'source' and any(
            'upstream/runtime/' + consumer in names and
            builder.includes_native_header(archive.read('upstream/runtime/' + consumer), name)
            for consumer in consumers)
        # SOURCE includes current project sources beside a settled older runtime.
        # An unused canonical file alone must not invent a runtime dependency.
        if not (source_ref or public in canonical or staged in bound or member in names):
            continue
        expected = canonical.get(public)
        if not isinstance(expected, str) or not SHA.fullmatch(expected) or bound.get(staged) != expected:
            fail('host support canonical/runtime inventory mismatch: ' + name)
        if manifest['kind'] == 'source':
            required.update((public, member))
            for path in (public, member):
                if path in names and manifest['files'][path]['sha256'] != expected:
                    fail('host support source binding mismatch: ' + path)


def verify_texture_labels(archive, manifest, names, required, previous=None):
    """Read-only SOURCE/PLAYER contract, including self-consistently rehashed ZIPs."""
    provenance = manifest['provenance']
    canonical = provenance.get('canonical_native_sources', {})
    bound = verified_source_files(provenance['runtime_source'])
    builder = build_helper()
    hooks = provenance.get('texture_label_hooks')
    asset = provenance.get('native_labels_package')
    member = 'diagnostics/build/' + builder.TEXTURE_LABEL_RECEIPT
    cmake = 'upstream/runtime/CMakeLists.txt'
    source_ref = manifest['kind'] == 'source' and (
        (cmake in names and b'runtime/src/at1_texture_labels.cpp' in archive.read(cmake)) or
        ('upstream/runtime/runtime/src/system.cpp' in names and
         b'at1_texture_labels' in archive.read('upstream/runtime/runtime/src/system.cpp')))
    active = source_ref or hooks is not None or asset is not None or member in names or TEXTURE_LABEL_PACKAGE in names or any(
        'native/' + n in canonical or runtime_native_path(n) in bound or 'native/' + n in names
        or 'upstream/runtime/' + runtime_native_path(n) in names for n in TEXTURE_LABEL_NATIVE_FILES
        if n not in builder.HOST_SUPPORT_HEADERS)
    if not active and 'texture_label_source_files' not in provenance:
        return
    sources = provenance.get('texture_label_source_files')
    expected_tools = builder.TEXTURE_LABEL_TOOLS
    if isinstance(sources, dict):
        # PLAYER carries hashes, not executable Python. Keep the exact optional
        # roster recorded by that producer, including historical standalone ones.
        expected_tools = (*expected_tools, *(name for name in builder.TEXTURE_LABEL_OPTIONAL_TOOLS if name in sources))
    if manifest['kind'] == 'source' and 'tools/artonelico_resources.py' in names:
        expected_tools = builder.texture_label_tools(archive.read('tools/artonelico_resources.py'),
            lambda name: archive.read(name) if name in names else b'')
    if not isinstance(sources, dict) or set(sources) != set(expected_tools):
        fail('texture-label source producer inventory missing')
    for name, value in sources.items():
        if (not isinstance(value, dict) or set(value) != {'size', 'sha256'} or type(value['size']) is not int
                or value['size'] <= 0 or not isinstance(value['sha256'], str) or not SHA.fullmatch(value['sha256'])):
            fail('texture-label source binding malformed: ' + name)
    mappings = {**builder.TEXTURE_LABEL_NATIVE_SOURCES, 'native/at1_native_ui.hpp': 'runtime/include/at1_native_ui.hpp'}
    expected = {name: canonical.get(name) for name in mappings}
    staged = {mirror: expected[name] for name, mirror in mappings.items()}
    if any(not isinstance(v, str) or not SHA.fullmatch(v) for v in expected.values()) or any(
            bound.get(mirror) != expected[name] for name, mirror in mappings.items()):
        fail('texture-label canonical/runtime source inventory mismatch')
    if manifest['kind'] == 'source':
        required.update((*sources, *mappings, *('upstream/runtime/' + n for n in mappings.values())))
        if cmake in names and b'runtime/src/at1_texture_labels.cpp' not in archive.read(cmake):
            fail('texture-label SOURCE CMake consumer missing')
        for name, value in sources.items():
            if name in names and manifest['files'][name] != value:
                fail('texture-label SOURCE tool/profile binding mismatch: ' + name)
        for name, mirror in mappings.items():
            for n in (name, 'upstream/runtime/' + mirror):
                if n in names and manifest['files'][n]['sha256'] != expected[name]:
                    fail('texture-label SOURCE canonical binding mismatch: ' + n)
        if hooks is not None or asset is not None or member in names or TEXTURE_LABEL_PACKAGE in names:
            fail('texture-label runtime payload/producer is PLAYER-only')
        return
    if hooks is not None or member in names:
        if not {'name_text_hooks', 'ui_source_profile'} <= provenance.keys():
            fail('texture-label archive requires name/UI producer provenance')
        if (not isinstance(hooks, dict) or set(hooks) != {'script', 'receipt', 'source_files', 'staged_module_sources'}
                or hooks.get('source_files') != sources
                or hooks.get('script') != sources['tools/instrument_texture_label_units.py']
                or hooks.get('staged_module_sources') != staged
                or manifest['files'].get(member) != hooks.get('receipt')):
            fail('texture-label archive producer inventory/binding mismatch')
        required.add(member)
        if member in names:
            record = json.loads(archive.read(member))
            profile_sha = sources[builder.TEXTURE_LABEL_PROFILE]['sha256']
            inputs = record.get('input', {}).get('files')
            outputs = record.get('files')
            if (not builder.valid_texture_label_hooks(record)
                    or record.get('instrumenter_sha256') != hooks['script']['sha256']
                    or record.get('module_sources') != expected or record.get('profile_sha256') != profile_sha
                    or record.get('input', {}).get('profile_sha256') != profile_sha
                    or record.get('input', {}).get('elf_sha256') != provenance.get('accepted_elf_sha256')
                    or not isinstance(inputs, dict) or not inputs or not isinstance(outputs, dict)
                    or set(inputs) != set(outputs) or (previous is not None and inputs != previous)):
                fail('texture-label archive transform/profile/chain mismatch')
    if asset is not None or TEXTURE_LABEL_PACKAGE in names:
        ru_names = {name for _, name, *_ in RU_PACKAGES}
        if (not isinstance(asset, dict) or set(asset) != {'format', 'file', 'producer'}
                or asset.get('format') != 'at1-native-label-package-v1' or hooks is None
                or asset.get('file') != manifest['files'].get(TEXTURE_LABEL_PACKAGE)
                or asset.get('producer') != sources['tools/build_native_labels.py'] or not ru_names <= names
                or provenance.get('ru_player_packages') != {n: manifest['files'][n] for n in ru_names}):
            fail('native labels package archive source/payload inventory mismatch')
        required.add(TEXTURE_LABEL_PACKAGE)
        if TEXTURE_LABEL_PACKAGE in names:
            with archive.open(TEXTURE_LABEL_PACKAGE) as stream:
                check_native_labels_prefix(stream.read(8), archive.getinfo(TEXTURE_LABEL_PACKAGE).file_size)


def verify_component_game_data(archive, manifest, record, data_names, launcher):
    """Check ZIP projection without extracting or executing bundled code."""
    producers = record.get('producer_sources')
    bound = verified_source_files(manifest['provenance']['runtime_source'])
    if not isinstance(producers, dict) or not all(valid_positive_binding(v) for v in producers.values()):
        fail('component game-data archive producer binding mismatch')
    tools = set(producers)
    if (tools not in (set(LEGACY_COMPONENT_TOOLS), set(STREAM_COMPONENT_TOOLS), set(COMPONENT_TOOLS))
            or (STREAM_RUNTIME in bound and STREAM_TOOL not in tools)
            or (RPK_RUNTIME in bound and RPK_TOOL not in tools)):
        fail('component game-data archive producer binding mismatch')
    files = manifest['files']
    streams, rpk = installed_stream_helper(), installed_rpk_helper()
    split_formats = {
        'game-data/' + streams.COMPONENT_PATH: ('STREAM.AFS', streams, streams.InstalledStream, STREAM_TOOL,
                                                STREAM_RUNTIME, streams.COMPONENT_PATH),
        'game-data/' + rpk.COMPONENT_PATH: ('RPK.BIN', rpk, rpk.InstalledRpk, RPK_TOOL, RPK_RUNTIME, rpk.PHYSICAL_PATH),
    }
    banks = {}
    layout = 'game-data/' + COMPONENT_LAYOUT
    imported_manifest = 'game-data/manifest.json'
    if not {layout, imported_manifest, 'game-data/boot.elf'} <= data_names:
        fail('component game-data archive inventory mismatch')
    for member, limit in ((layout, COMPONENT_MAX_INDEX), (imported_manifest, COMPONENT_MAX_MANIFEST)):
        if not 0 < archive.getinfo(member).file_size <= limit:
            fail('component game-data archive size bound: ' + member)
    raw = archive.read(layout)
    if not raw.endswith(b'\n') or b'\r' in raw or not 3 <= raw.count(b'\n') <= COMPONENT_MAX_ROWS + 2:
        fail('component game-data layout framing/limit')
    magic, identity, *lines = raw[:-1].decode('ascii').split('\n')
    logical = record['logical_bytes']
    geometry, sep, source_sha = identity.partition('\t')
    if (magic != 'AT1LAY01' or not sep or not SHA.fullmatch(source_sha)
            or logical > COMPONENT_MAX_LOGICAL or geometry != str(logical)):
        fail('component game-data layout identity/geometry mismatch')
    cursor, extents, rows = 0, {}, []
    # Track directory aliases too: differently cased parents and file/dir
    # collisions cannot be reproduced by an ordinary Windows ZIP extraction.
    paths = {'manifest.json': ('manifest.json', False), COMPONENT_LAYOUT: (COMPONENT_LAYOUT, False),
             'fonts.at1res': ('fonts.at1res', False),
             'fonts.at1res.d': ('fonts.at1res.d', False)}
    for line in lines:
        match = re.fullmatch(r'(0|[1-9][0-9]{0,10})\t([1-9][0-9]{0,10})\t([a-f0-9]{64})\t(.+)', line)
        if not match:
            fail('component game-data layout extent syntax')
        start, length, sha, name = match.groups()
        size = int(length)
        if int(start) != cursor or size > logical - cursor:
            fail('component game-data layout extent coverage')
        cursor += size
        parts = safe_name(name).split('/')
        if len(parts) > 18 or any(not re.fullmatch(r'[A-Za-z0-9_][A-Za-z0-9_.-]{0,254}', part) for part in parts):
            fail('component game-data layout path syntax: ' + name)
        for i in range(1, len(parts) + 1):
            path = '/'.join(parts[:i])
            is_dir = i < len(parts)
            key = path.casefold()
            if key in paths and (not is_dir or paths[key] != (path, True)):
                fail('component game-data layout path collision: ' + name)
            paths[key] = (path, is_dir)
        member = 'game-data/' + name
        expected = {'size': size, 'sha256': sha}
        if member in split_formats:
            label, helper, bank_type, tool, reader, physical_path = split_formats[member]
            prefix = 'game-data/' + physical_path + '/'
            split_names = {path for path in data_names if path.startswith(prefix)}
            matches = helper.matches_component(name, int(start), size, sha)
            if split_names:
                if tool not in tools or reader not in bound or member in data_names or not matches:
                    fail(f'component game-data archive split {label} binding mismatch')
                compat = prefix + helper.COMPAT_FILE
                if compat not in split_names or archive.getinfo(compat).file_size != helper.COMPAT_BYTES:
                    fail(f'component game-data archive split {label} complement missing or wrong size')
                bank = bank_type(archive.read(compat))
                if split_names != {prefix + child for child in bank.files}:
                    fail(f'component game-data archive split {label} inventory mismatch')
                for child, length in bank.files.items():
                    target = prefix + child
                    if files[target]['size'] != length or archive.getinfo(target).file_size != length:
                        fail(f'component game-data archive split {label} member size mismatch: {child}')
                banks[member] = (prefix, bank)
            elif tool in tools and (helper is streams or matches or files['game-data/boot.elf']['sha256'] == rpk.ELF_SHA256):
                fail(f'component game-data archive must ship split {label}, not the original archive')
        if member not in banks and (files.get(member) != expected or member not in data_names
                                    or archive.getinfo(member).file_size != size):
            fail('component game-data layout member binding mismatch: ' + name)
        extents[member] = expected
        rows.append({'path': name, **expected})
    if cursor != logical or 'game-data/boot.elf' not in extents:
        fail('component game-data layout extent coverage/boot ELF missing')
    boot = extents['game-data/boot.elf']
    if boot['size'] > 64 << 20:
        fail('component game-data archive boot ELF size bound')
    rpk_member = 'game-data/' + rpk.COMPONENT_PATH
    if RPK_TOOL in tools and boot['sha256'] == rpk.ELF_SHA256 and rpk_member not in banks:
        fail('component game-data archive must ship split RPK.BIN for the pinned boot ELF')
    if rpk_member in banks:
        if boot != {'size': rpk.ELF_BYTES, 'sha256': rpk.ELF_SHA256}:
            fail('component game-data archive split RPK.BIN boot ELF binding mismatch')
        if (logical, source_sha) != component_disc_identity():
            fail('component game-data archive split RPK.BIN logical source binding mismatch')
    disk_names = {*extents, layout, imported_manifest}
    for member, (prefix, bank) in banks.items():
        folded_prefix = prefix.casefold()
        if any(path.casefold().startswith(folded_prefix) or path.casefold() == folded_prefix[:-1]
               for path in extents if path != member):
            fail('component game-data archive split and logical paths overlap: ' + prefix)
        disk_names.remove(member)
        disk_names.update(prefix + child for child in bank.files)
    if data_names != disk_names:
        fail('component game-data archive inventory mismatch')
    rows.append({'path': COMPONENT_LAYOUT, 'size': len(raw), 'sha256': hashlib.sha256(raw).hexdigest()})
    try:
        original = decode_json(archive.read(imported_manifest).decode('utf-8'), imported_manifest)
    except RecursionError as error:
        raise ValueError('component game-data manifest nesting limit') from error
    fixed = {'schema': 2, 'kind': 'at1-native-game-data', 'format': 'AT1LAY01', 'sector_bytes': 2048,
             'logical_bytes': logical, 'source_sha256': source_sha, 'boot_program': 'cdrom0:\\SLPS_256.04;1'}
    if (set(original) != {*fixed, 'files'} or any(type(original[k]) is not type(v) or original[k] != v for k, v in fixed.items())
            or not isinstance(original['files'], list) or original['files'] != rows
            or any(type(row['size']) is not int for row in original['files'])):
        fail('component game-data imported manifest/layout mismatch')
    if launcher.get('renderer') != 'native':
        fail('component game-data archive requires native bundled launcher defaults')
    return extents, source_sha, banks


def verify_archive(path: Path) -> dict:
    with zipfile.ZipFile(path) as archive:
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
        kind = manifest['kind']
        game_record = provenance.get('game_data')
        component_data = isinstance(game_record, dict) and game_record.get('format') == COMPONENT_FORMAT
        if 'native_game_data' in provenance or ('game_data' in provenance and not component_data):
            fail('retired game-data archive format; expected AT1LAY01 component data')
        if kind == 'source' and (RU_BATTLE_TEXT in names or 'ru_battle_text' in provenance):
            fail('RU battle text is PLAYER-only')
        if kind == 'player' and any(PurePosixPath(name).suffix.casefold() in RETIRED_DISC_SUFFIXES for name in names):
            fail('retired PAK/ISO archive member; import with build_component_data.py')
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
        native_only = manifest.get('native_only', False)
        if type(native_only) is not bool:
            fail('invalid native-only manifest flag')
        if native_only:
            if any(name.startswith(('gs/', 'upstream/gs/', 'licenses/gs/')) for name in names):
                fail('native-only archive contains external GS payload')
            if ('gs_source' in provenance or 'gs_binding' in provenance or
                    'gs' in provenance.get('producer_receipts', {})):
                fail('native-only archive contains external GS provenance')
            if kind == 'player' and launcher.get('renderer') != 'native':
                fail('native-only PLAYER must explicitly select native renderer')
        if set(manifest['files']) | {'package-manifest.json'} != names:
            fail('archive membership mismatch')
        # Complete vendored identities bind ordinary sources too, not only
        # the native modules with feature-specific gates below. Rewriting a
        # ZIP's member hashes must not detach it from the reviewed inventory.
        for scope in (('runtime',) if native_only else ('runtime', 'gs')):
            identity = manifest['provenance'][scope + '_source']
            sources = verified_source_files(identity)
            if manifest['kind'] != 'source' or identity.get('binding_format') != 'at1-source-tree-v1':
                continue
            prefix = 'upstream/' + scope + '/'
            expected = {prefix + name: value for name, value in sources.items()
                        if included_upstream_source(name, gs=scope == 'gs')}
            if {name for name in names if name.startswith(prefix)} != set(expected):
                fail('archive complete ' + scope + ' source inventory mismatch')
            if any(manifest['files'][name].get('sha256') != value for name, value in expected.items()):
                fail('archive complete ' + scope + ' source binding mismatch')
        embedded = 'entrypoint' in provenance
        if embedded:
            startup_sources = provenance.get('project_build_inputs', {}).get('launcher_sources', {})
            if (kind != 'player' or not native_only or provenance['entrypoint'] != EMBEDDED_PLAYER_ENTRY
                    or set(provenance.get('producer_receipts', {})) != {'runtime'}
                    or not valid_positive_binding(provenance['producer_receipts']['runtime'])
                    or provenance.get('accepted_elf_sha256') != RESOURCE_ELF_SHA
                    or not isinstance(startup_sources, dict) or not EMBEDDED_ENTRY_SOURCES <= set(startup_sources)
                    or any(not isinstance(sha, str) or not SHA.fullmatch(sha) for sha in startup_sources.values())
                    or {name for name in names if Path(name).suffix.casefold() == '.exe'} != {'ArTonelico.exe'}):
                fail('embedded Windows startup archive inventory mismatch')
        component_extents, source_sha, split_components = {}, None, {}
        if component_data and 'game-data' in folded:
            fail('component game-data archive root is not a directory')
        data_names = {n for n in names if n.casefold().startswith('game-data/')}
        loose_names = {n for n in data_names if n.startswith(LOOSE_PREFIX)}
        if loose_names or 'loose_resources' in provenance:
            if (not component_data or kind != 'player' or 'native_slices' not in provenance
                    or provenance.get('accepted_elf_sha256') != RESOURCE_ELF_SHA
                    or provenance.get('loose_resources') != loose_inventory(manifest['files'])):
                fail('loose resources require a retail component PLAYER and exact source inventory')
            data_names -= loose_names
        resource = manifest['provenance'].get('native_resources')
        resource_name = 'game-data/fonts.at1res'
        directory_names = {n for n in names if n.startswith(resource_name+'/')}
        if resource is not None or resource_name in names or directory_names:
            selected = manifest['provenance'].get('resource_manifest', {}).get('package', {})
            selected_blob = {'size': selected.get('blob_bytes'), 'sha256': selected.get('blob_sha256')}
            directory=isinstance(resource,dict) and resource.get('format')==RESOURCE_DIRECTORY_FORMAT
            expected_fields={'format','elf_sha256','blob','producer'} | ({'files','layout_tools'} if directory else set())
            if (manifest['kind']!='player' or not isinstance(resource,dict)
                    or set(resource)!=expected_fields
                    or resource.get('format') not in ('at1-native-resources-v1',RESOURCE_DIRECTORY_FORMAT)
                    or resource.get('elf_sha256')!=selected.get('elf_sha256')
                    or manifest['provenance'].get('accepted_elf_sha256')!=selected.get('elf_sha256')
                    or resource.get('blob')!=selected_blob
                    or (not directory and (directory_names or manifest['files'].get(resource_name)!=selected_blob))
                    or resource.get('producer')!=manifest['provenance'].get('native_slice_tools',{}).get(resource_producer_tool(selected))
                    or 'native_slices' not in manifest['provenance']):
                fail('native resource archive binding/inventory mismatch')
            if directory:
                data_names -= verify_resource_directory(archive,names,selected,resource,manifest['files'])
            else:
                data_names.discard(resource_name)  # optional asset outside the disc layout
        if game_record is not None or data_names:
            if (kind != 'player' or not isinstance(game_record, dict)
                    or set(game_record) != {'format', 'logical_bytes', 'files', 'producer_sources'}
                    or type(game_record.get('logical_bytes')) is not int
                    or game_record['logical_bytes'] <= 0 or game_record['logical_bytes'] % 2048
                    or 'game-data/boot.elf' not in data_names
                    or not isinstance(game_record.get('files'), dict) or set(game_record['files']) != data_names):
                fail('game-data archive inventory mismatch')
            for name in data_names:
                if (not valid_positive_binding(game_record['files'][name])
                        or game_record['files'][name] != manifest['files'][name]):
                    fail('game-data archive source binding mismatch: ' + name)
            if game_record['files']['game-data/boot.elf']['sha256'] != manifest['provenance'].get('accepted_elf_sha256'):
                fail('game-data archive boot ELF/runtime mismatch')
            component_extents, source_sha, split_components = verify_component_game_data(archive, manifest, game_record, data_names, launcher)
        verify_bundled_art(archive, manifest, names, launcher)
        required = {*FONT_FILES, *READER_FILES, 'NOTICES.md', 'licenses/runtime/LICENSE'}
        localized=manifest['provenance'].get('texture_localization')
        locale_names={n for n in names if n==TEXTURE_LOCALE_MANIFEST or n.startswith('localization/ru-opening/textures/')}
        if localized is not None or locale_names:
            if (manifest['kind']!='player' or not isinstance(localized,dict)
                    or set(localized)!={'format','locale','elf_sha256','files','coverage_verified'}
                    or localized.get('format')!='at1-texture-localization-v1' or localized.get('locale')!='ru'
                    or localized.get('elf_sha256')!=RESOURCE_ELF_SHA or localized.get('coverage_verified') is not False
                    or manifest['provenance'].get('accepted_elf_sha256')!=RESOURCE_ELF_SHA
                    or 'native_hd' not in manifest['provenance'] or TEXTURE_LOCALE_MANIFEST not in names):
                fail('texture localization archive provenance/inventory missing')
            if archive.getinfo(TEXTURE_LOCALE_MANIFEST).file_size>8<<20:fail('texture localization manifest size bound')
            doc=texture_locale_manifest(archive.read(TEXTURE_LOCALE_MANIFEST))
            expected={TEXTURE_LOCALE_MANIFEST,*('localization/ru-opening/'+r['path'] for r in doc['textures'])}
            required.update(expected)
            if locale_names!=expected or localized['files']!={n:manifest['files'][n] for n in locale_names}:
                fail('texture localization archive required payload mismatch')
            for row in doc['textures']:
                name='localization/ru-opening/'+row['path']
                if manifest['files'].get(name)!={k:row[k] for k in ('size','sha256')}:
                    fail('texture localization archive source binding mismatch')
                with archive.open(name) as f:header=f.read(128)
                if len(header)!=128 or header[:4]!=b'DDS ' or struct.unpack_from('<I',header,4)[0]!=124 or struct.unpack_from('<II',header,12)!=(row['height'],row['width']):
                    fail('texture localization archive DDS header/dimensions')
        frontend = manifest['provenance'].get('frontend_sources')
        frontend_ref = (manifest['kind'] == 'source' and 'native/port_launcher.cpp' in names
                        and b'at1_launcher_frontend.hpp' in archive.read('native/port_launcher.cpp'))
        if frontend is not None or frontend_ref or set(FRONTEND_FILES) & names:
            if not isinstance(frontend, dict) or set(frontend) != set(FRONTEND_FILES):
                fail('frontend archive inventory mismatch')
            for name, record in frontend.items():
                if (not isinstance(record, dict) or set(record) != {'size', 'sha256'}
                        or type(record['size']) is not int or record['size'] <= 0
                        or not isinstance(record['sha256'], str) or not SHA.fullmatch(record['sha256'])):
                    fail('frontend archive source binding missing: ' + name)
                if manifest['kind'] == 'source':
                    required.update((*FRONTEND_FILES, 'native/port_launcher.cpp', 'tools/build_launcher.py'))
                    if name in names and manifest['files'][name] != record:
                        fail('frontend SOURCE content binding mismatch: ' + name)
                elif manifest['provenance'].get('project_build_inputs', {}).get('launcher_sources', {}).get(name) != record['sha256']:
                    fail('frontend PLAYER producer binding mismatch: ' + name)
        verify_host_support(archive, manifest, names, required)
        bound_runtime = verified_source_files(manifest['provenance']['runtime_source'])
        canonical_settings = manifest['provenance'].get('canonical_native_sources', {}).get('native/at1_player_settings.hpp')
        settings_ref = (manifest['kind'] == 'source' and 'native/port_launcher.cpp' in names
                        and b'at1_player_settings.hpp' in archive.read('native/port_launcher.cpp'))
        if (canonical_settings is not None or settings_ref or 'host/at1_player_settings.hpp' in bound_runtime
                or 'host/settings.hpp' in bound_runtime or 'native/at1_player_settings.hpp' in names):
            if (not isinstance(canonical_settings, str) or not SHA.fullmatch(canonical_settings)
                    or bound_runtime.get('host/at1_player_settings.hpp') != canonical_settings
                    or not {'host/settings.hpp', 'host/quickmenu.hpp'} <= set(bound_runtime)):
                fail('in-game settings canonical/runtime inventory mismatch')
            if manifest['kind'] == 'source':
                required.update(('native/at1_player_settings.hpp', 'upstream/runtime/host/at1_player_settings.hpp',
                                 'upstream/runtime/host/settings.hpp', 'upstream/runtime/host/quickmenu.hpp'))
                for member in ('native/at1_player_settings.hpp', 'upstream/runtime/host/at1_player_settings.hpp'):
                    if member in names and manifest['files'][member]['sha256'] != canonical_settings:
                        fail('in-game settings source binding mismatch: ' + member)
            elif manifest['provenance'].get('project_build_inputs', {}).get('launcher_sources', {}).get('native/at1_player_settings.hpp') != canonical_settings:
                fail('in-game settings launcher producer inventory mismatch')
        cursors = manifest['provenance'].get('cursor_assets')
        if 'host/at1_cursor.hpp' in bound_runtime or cursors is not None:
            if not isinstance(cursors, dict) or set(cursors) != set(CURSOR_FILES):
                fail('cursor archive inventory mismatch')
            required.update(CURSOR_FILES)
            for name in CURSOR_FILES:
                if name in names and manifest['files'][name] != cursors[name]:
                    fail('cursor archive source binding mismatch: ' + name)
            if manifest['kind'] == 'source':
                required.update(('assets/cursors/at1-crystal.svg', 'tools/build_input_cursor.py'))
        if manifest['kind'] == 'player':
            required |= {*RUNTIME_FILES, 'licenses/wgpu/LICENSE.MIT', 'licenses/wgpu/LICENSE.APACHE', 'licenses/wgpu/NOTICE'}
            if not embedded:
                required.add('ArTonelicoLauncher.exe')
            if not native_only:
                required |= {'gs/pcsx2gs.dll', *('gs/' + n for n in GS_RESOURCES)}
            ru_names = {name for _, name, *_ in RU_PACKAGES}
            ru_record = manifest['provenance'].get('ru_player_packages')
            if ru_record is not None and (not isinstance(ru_record, dict) or set(ru_record) != ru_names):
                fail('invalid RU PLAYER package inventory')
            if ru_names & names or ru_record is not None:
                if not ru_names <= names:
                    fail('paired RU PLAYER packages missing')
                for _, name, magic, limit in RU_PACKAGES:
                    if ru_record is not None and ru_record[name] != manifest['files'][name]:
                        fail('RU PLAYER package binding mismatch: ' + name)
                    if not len(magic) <= archive.getinfo(name).file_size <= limit:
                        fail('RU package size bound: ' + name)
                    with archive.open(name) as stream:
                        if stream.read(len(magic)) != magic:
                            fail('RU package magic mismatch: ' + name)
            edits = manifest['provenance'].get('ru_opening_edits')
            if edits is not None or RU_OPENING_EDITS in names:
                if (not ru_names <= names or RU_OPENING_EDITS not in names
                        or edits is None or edits != manifest['files'].get(RU_OPENING_EDITS)):
                    fail('RU opening edits binding or baseline package missing')
                required.add(RU_OPENING_EDITS_DOC)
                with archive.open(RU_OPENING_EDITS) as stream:
                    validate_ru_opening_edits(stream.read(RU_OPENING_EDITS_LIMIT + 1),
                                              manifest['files'][RU_PACKAGES[0][1]]['sha256'])
            battle = provenance.get('ru_battle_text')
            if battle is not None or RU_BATTLE_TEXT in names:
                parser_sha = provenance.get('canonical_native_sources', {}).get(RU_BATTLE_TEXT_HEADER)
                launcher_sources = provenance.get('project_build_inputs', {}).get('launcher_sources', {})
                runtime_sources = verified_source_files(provenance['runtime_source'])
                if (not {RU_BATTLE_TEXT, TEXTURE_LABEL_PACKAGE, *ru_names} <= names
                        or battle is None or battle != manifest['files'].get(RU_BATTLE_TEXT)
                        or not isinstance(parser_sha, str) or not SHA.fullmatch(parser_sha)
                        or launcher_sources.get(RU_BATTLE_TEXT_HEADER) != parser_sha
                        or runtime_sources.get('runtime/include/at1_battle_text.hpp') != parser_sha):
                    fail('RU battle text is missing its runtime/launcher parser or caption package binding')
                required.add(RU_BATTLE_TEXT_DOC)
                with archive.open(RU_BATTLE_TEXT) as stream:
                    validate_ru_battle_text(stream.read(RU_BATTLE_TEXT_LIMIT + 1))
            bound = verified_source_files(manifest['provenance']['runtime_source'])
            canonical = manifest['provenance'].get('canonical_native_sources', {})
            refuse_retired_pak_sources((*bound, *canonical))
            component_modules = (*COMPONENT_NATIVE_FILES, *(n for n in SPLIT_NATIVE_FILES
                                 if runtime_native_path(n) in bound or 'native/' + n in canonical))
            for hook, label, group in (('name_text_hooks', 'name', NAME_NATIVE_FILES),
                                       ('system_menu_hooks', 'System UI', SYSTEM_NATIVE_FILES),
                                       ('battle_pointer_hooks', 'battle pointer', BATTLE_NATIVE_FILES),
                                       ('component_game_data', 'component game data', component_modules)):
                if ((hook == 'component_game_data' and (component_data or any(n in bound for n in COMPONENT_CONSUMERS[1:])))
                        or hook in provenance or any(
                        'native/' + n in canonical or runtime_native_path(n) in bound for n in group)):
                    for name in group:
                        expected = canonical.get('native/' + name)
                        if (not isinstance(expected, str) or not SHA.fullmatch(expected)
                                or expected != bound.get(runtime_native_path(name))):
                            fail('archive ' + label + ' canonical/runtime source binding mismatch: ' + name)
                    if hook == 'component_game_data' and any(not isinstance(bound.get(name), str)
                            or not SHA.fullmatch(bound[name]) for name in COMPONENT_CONSUMERS):
                        fail('archive component game data runtime consumer binding mismatch')
            if component_data and not embedded and not {'native/port_launcher.cpp', 'tools/build_launcher.py'} <= set(
                    manifest['provenance'].get('project_build_inputs', {}).get('launcher_sources', {})):
                fail('component game-data archive launcher producer binding missing')
        else:
            required |= {'SOURCE-BUILD.md', 'tools/package_port.py', 'upstream/runtime/CMakeLists.txt'}
            if 'tools/package_port.py' in names:
                exporter = archive.read('tools/package_port.py')
                if b'RESOURCE_DIRECTORY_FORMAT =' in exporter:
                    required.update(RESOURCE_DIRECTORY_TOOLS)
                if b'BUNDLED_ART_FORMAT =' in exporter:
                    required.add(BUNDLED_ART_TOOL)
            consumers = ('tools/build_windows.py', 'tools/instrument_pointer_units.py',
                         'tools/instrument_recipe_pointer_units.py', 'tools/instrument_battle_pointer_units.py')
            if any(input_profile_dependency(archive.read(n)) for n in consumers if n in names):
                required.add('tools/input_source_profiles.py')
            if 'tools/instrument_resource_units.py' in names:
                scene = scene_source_tools(archive.read('tools/instrument_resource_units.py'))
                required.update(build_helper().composition_source_tools(scene,
                    lambda name: archive.read(name) if name in names else b''))
            if not native_only:
                required.add('upstream/gs/' + GS_ROOT + 'pcsx2-gs/CMakeLists.txt')
            bound = verified_source_files(manifest['provenance']['runtime_source'])
            canonical = manifest['provenance'].get('canonical_native_sources', {})
            authored_catalogs = {PC_SETTINGS_TEXT_SAMPLE} if PC_SETTINGS_TEXT_HEADER in canonical else set()
            if any(non_source_member(n) or (n.startswith('localization/') and Path(n).suffix != '.md'
                                            and n not in authored_catalogs) for n in names):
                fail('non-source archive member')
            ru_runtime = any(runtime_native_path(n) in bound
                             or 'upstream/runtime/' + runtime_native_path(n) in names for n in RU_NATIVE_FILES)
            cmake = 'upstream/runtime/CMakeLists.txt'
            system_reference = cmake in names and b'runtime/src/at1_system_menu.cpp' in archive.read(cmake)
            system_runtime = system_reference or any(runtime_native_path(n) in bound or 'native/' + n in canonical
                                 or 'upstream/runtime/' + runtime_native_path(n) in names for n in SYSTEM_NATIVE_FILES)
            if system_runtime and cmake in names and not system_reference:
                fail('archive native System CMake consumer missing')
            name_runtime = 'name_text_hooks' in manifest['provenance'] or any(
                runtime_native_path(n) in bound or 'native/' + n in canonical or 'native/' + n in names
                or 'upstream/runtime/' + runtime_native_path(n) in names for n in NAME_NATIVE_FILES)
            if name_runtime:
                required.update(name_source_tools(lambda name: archive.read(name) if name in names else b''))
            if 'tools/artonelico_resources.py' in names:
                required.update(resource_codec_tools(archive.read('tools/artonelico_resources.py')))
            battle_runtime = any(runtime_native_path(n) in bound or 'native/' + n in canonical
                                 or 'upstream/runtime/' + runtime_native_path(n) in names for n in BATTLE_NATIVE_FILES)
            if battle_runtime:
                required.add('tools/instrument_battle_pointer_units.py')
            def read_runtime(name):
                member = 'upstream/runtime/' + name
                return archive.read(member) if member in names else b''
            refuse_retired_pak_sources((*names, *bound, *canonical), read_runtime)
            component_runtime = component_data_reference(read_runtime) or any(
                runtime_native_path(n) in bound or 'native/' + n in canonical
                or 'upstream/runtime/' + runtime_native_path(n) in names for n in COMPONENT_NATIVE_FILES)
            if component_runtime:
                if b'runtime/src/at1_game_data_layout.cpp' not in read_runtime('CMakeLists.txt'):
                    fail('archive native component game-data CMake consumer missing')
                for name in COMPONENT_CONSUMERS:
                    member = 'upstream/runtime/' + name
                    required.add(member)
                    if member in names and manifest['files'][member]['sha256'] != bound.get(name):
                        fail('archive component game-data runtime consumer binding mismatch: ' + name)
            split_readers = component_split_readers(bound, read_runtime, lambda n: 'upstream/runtime/' + n in names)
            tools = manifest['provenance'].get('component_data_tools')
            if component_runtime or COMPONENT_BUILDER in names or 'component_data_tools' in manifest['provenance']:
                expected_tools = component_tool_closure(archive.read, names.__contains__, split_readers)
                if not isinstance(tools, dict) or set(tools) != set(expected_tools):
                    fail('archive component game-data tool inventory mismatch')
                required.update(expected_tools)
                for name, expected in tools.items():
                    if not valid_positive_binding(expected) or (name in names and manifest['files'][name] != expected):
                        fail('archive component game-data tool binding mismatch: ' + name)
            for name in (*TEXT_NATIVE_FILES, *(RU_NATIVE_FILES if ru_runtime else ()),
                         *(SYSTEM_NATIVE_FILES if system_runtime else ()),
                         *(NAME_NATIVE_FILES if name_runtime else ()), *(BATTLE_NATIVE_FILES if battle_runtime else ()),
                         *(COMPONENT_NATIVE_FILES if component_runtime else ()), *split_readers):
                public, staged = 'native/' + name, runtime_native_path(name)
                required |= {public, 'upstream/runtime/' + staged}
                if not {public, 'upstream/runtime/' + staged} <= names:
                    continue  # report the complete missing inventory below
                for member in (public, 'upstream/runtime/' + staged):
                    expected = manifest['files'][member]['sha256']
                    if (expected != manifest['files'].get(public, {}).get('sha256')
                            or (staged in bound and expected != bound[staged])
                            or (canonical and canonical.get(public) != expected)
                            or (name in (*SYSTEM_NATIVE_FILES, *NAME_NATIVE_FILES, *BATTLE_NATIVE_FILES,
                                         *COMPONENT_NATIVE_FILES, *SPLIT_NATIVE_FILES) and
                                (bound.get(staged) != expected or canonical.get(public) != expected))):
                        fail('archive canonical native source binding mismatch: ' + member)
        provenance = manifest['provenance']
        canonical = provenance.get('canonical_native_sources', {})
        if PC_SETTINGS_TEXT_HEADER in canonical:
            required.update((PC_SETTINGS_TEXT_SAMPLE, PC_SETTINGS_TEXT_GUIDE, 'localization/README.md'))
        ui_profile = provenance.get('ui_source_profile')
        ui_required = ('tools/instrument_ui_text_units.py' in names
                       or 'diagnostics/build/at1-ui-instrumentation.json' in names
                       or 'name_text_hooks' in provenance
                       or 'system_menu_hooks' in provenance
                       or (provenance['runtime_source'].get('binding_format') == 'at1-source-tree-v1'
                           and any('native/' + n in canonical for n in ('at1_ui_text.hpp', 'at1_ui_text.cpp'))))
        if ui_profile is not None or ui_required:
            builder = build_helper()
            expected_paths = {builder.UI_PROFILE_SOURCE,builder.UI_PROFILE_VALIDATOR}
            if (not isinstance(ui_profile,dict) or set(ui_profile)!={'profile','sources'} or
                    not isinstance(ui_profile['sources'],dict) or set(ui_profile['sources'])!=expected_paths):
                fail('UI source profile archive inventory mismatch')
            profile = ui_profile['profile']
            for name, value in ui_profile['sources'].items():
                if (not isinstance(value,dict) or set(value)!={'size','sha256'} or
                        type(value['size']) is not int or value['size']<=0 or
                        not isinstance(value['sha256'],str) or not SHA.fullmatch(value['sha256'])):
                    fail('UI source profile archive source binding malformed: '+name)
            if (not isinstance(profile,dict) or set(profile)!={'id','sha256','path','validator_sha256'} or
                    profile['path']!=builder.UI_PROFILE_SOURCE or
                    ui_profile['sources'][builder.UI_PROFILE_SOURCE].get('sha256')!=profile['sha256'] or
                    ui_profile['sources'][builder.UI_PROFILE_VALIDATOR].get('sha256')!=profile['validator_sha256']):
                fail('UI source profile archive binding mismatch')
            if manifest['kind']=='source':
                required.update((*expected_paths,'tools/instrument_ui_text_units.py'))
                for name, value in ui_profile['sources'].items():
                    if name in names and manifest['files'][name]!=value:
                        fail('UI source profile SOURCE binding mismatch: '+name)
                if profile['path'] in names:
                    if archive.getinfo(profile['path']).file_size > 128 * 1024:
                        fail('UI source profile archive size bound')
                    parsed = builder.ui_profile_validator().parse_profile(archive.read(profile['path']))
                    if parsed.name != profile['id'] or parsed.profile_sha256 != profile['sha256']:
                        fail('UI source profile SOURCE identity mismatch')
            else:
                member = 'diagnostics/build/at1-ui-instrumentation.json'
                required.add(member)
                if member in names:
                    record = json.loads(archive.read(member))
                    if (record.get('source_profile')!=profile or
                            record.get('input',{}).get('profile_sha256')!=profile['sha256'] or
                            record.get('input',{}).get('profile_id')!=profile['id']):
                        fail('UI source profile archive transform mismatch')
                    system = system_hook_sources(provenance.get('system_menu_hooks', {}), record,
                                                 canonical, bound_runtime)
                    expected_system = {'staged_module_sources': system} if system else None
                    if provenance.get('system_menu_hooks') != expected_system:
                        fail('System UI archive producer inventory mismatch')
        bound = verified_source_files(provenance['runtime_source'])
        previous = None
        slices = ('native_slices' in provenance or 'native_slice_tools' in provenance or resource is not None or any(
            'native/'+n in canonical or 'native/'+n in names or runtime_native_path(n) in bound
            or 'upstream/runtime/'+runtime_native_path(n) in names for n in SLICE_NATIVE_FILES))
        if slices:
            tools = provenance.get('native_slice_tools')
            resource_manifest = provenance.get('resource_manifest')
            if (not isinstance(resource_manifest,dict) or
                    set(resource_manifest)!={'format','profile','package','sources'} or
                    resource_manifest['format']!='at1-resource-manifest-v1'):
                fail('native resource manifest inventory missing')
            resource_helper = build_helper().resource_profile()
            header = resource_helper.manifest_header(resource_manifest['package'], resource_manifest['profile']).encode()
            pins = resource_manifest['sources']
            selected_path = 'config/native-resource-package.json'
            selected = (selected_path,) if isinstance(pins,dict) and selected_path in pins else ()
            pin_names = {'native/at1_resource_manifest.hpp','tools/resource_profile.py',
                         'config/native-resource-profile.json',*selected}
            if (not isinstance(pins,dict) or set(pins)!=pin_names or
                    any(not isinstance(h,str) or not SHA.fullmatch(h) for h in pins.values()) or
                    hashlib.sha256(header).hexdigest()!=pins['native/at1_resource_manifest.hpp'] or
                    canonical.get('native/at1_resource_manifest.hpp')!=pins['native/at1_resource_manifest.hpp']):
                fail('native resource generated manifest binding mismatch')
            if not selected and resource_manifest['package']!=resource_manifest['profile']['default_package']:
                fail('native resource package has no reviewed selection receipt')
            if (selected and resource_manifest['package'].get('resource_profile_sha256')!=pins['config/native-resource-profile.json']):
                fail('native resource selected profile binding mismatch')
            # Old player receipts contain the standalone registry; no Python runs in
            # a player bundle. Source bundles can and must bind their exact closure.
            tool_inventory = SLICE_TOOLS
            if isinstance(tools,dict):
                tool_inventory = (*SLICE_TOOLS, *(n for n in (
                    'tools/at1_tim2.py', 'tools/at1_lzr.py', 'tools/instrument_scene_units.py',
                    'tools/at1_pak.py', 'tools/at1_iso_root.py') if n in tools),
                    *(resource_helper.SCENE_OBSERVER_INPUTS if 'tools/instrument_battle_pointer_units.py' in tools else ()))
            if manifest['kind']=='source' and 'tools/asset_registry.py' in names:
                tool_inventory = slice_source_tools(archive.read('tools/asset_registry.py'),
                    archive.read('tools/artonelico_resources.py') if 'tools/artonelico_resources.py' in names else b'',
                    archive.read('tools/instrument_resource_units.py') if 'tools/instrument_resource_units.py' in names else b'',
                    lambda name: archive.read(name) if name in names else b'')
            tool_inventory = (*tool_inventory, *edited_resource_tools(resource_manifest['package']))
            if not isinstance(tools,dict) or set(tools)!=set((*tool_inventory,*selected)):
                fail('native slice tool inventory missing')
            for name, b in tools.items():
                if (not isinstance(b,dict) or set(b)!={'size','sha256'} or type(b['size']) is not int
                        or b['size']<=0 or not isinstance(b['sha256'],str) or not SHA.fullmatch(b['sha256'])):
                    fail('native slice tool binding missing: '+name)
            for name in ('tools/resource_profile.py','config/native-resource-profile.json',*selected):
                if tools[name]['sha256']!=pins[name]:
                    fail('native resource profile/tool inventory mismatch: '+name)
            archived_slice_files = archive_slice_native_files(archive, manifest, names)
            for name in archived_slice_files:
                public, staged = 'native/'+name, runtime_native_path(name)
                value = canonical.get(public)
                if not isinstance(value,str) or not SHA.fullmatch(value) or bound.get(staged)!=value:
                    fail('native slice canonical/runtime binding mismatch: '+name)
                if manifest['kind']=='source':
                    required.update((public,'upstream/runtime/'+staged))
                    for member in (public,'upstream/runtime/'+staged):
                        if member in names and manifest['files'][member]['sha256']!=value:
                            fail('native slice SOURCE binding mismatch: '+member)
            if any(not isinstance(bound.get(n),str) or not SHA.fullmatch(bound[n]) for n in ADX_SOURCES):
                fail('native ADX decoder source inventory missing')
            if manifest['kind']=='source':
                required.update((*tool_inventory, *selected, *('upstream/runtime/'+n for n in ADX_SOURCES),
                                 'upstream/runtime/host/main.cpp','upstream/runtime/host/music_capture_file.hpp','upstream/runtime/runtime/src/system.cpp'))
                for name,b in tools.items():
                    if name in names and manifest['files'][name]!=b:
                        fail('native slice SOURCE tool binding mismatch: '+name)
                if 'config/native-resource-profile.json' in names and json.loads(archive.read('config/native-resource-profile.json'))!=resource_manifest['profile']:
                    fail('native resource SOURCE profile content mismatch')
                if selected and selected_path in names and json.loads(archive.read(selected_path))!=resource_manifest['package']:
                    fail('native resource SOURCE package selection mismatch')
                for name in ADX_SOURCES:
                    member = 'upstream/runtime/'+name
                    if member in names and manifest['files'][member]['sha256']!=bound[name]:
                        fail('native ADX SOURCE binding mismatch')
                cmake = 'upstream/runtime/CMakeLists.txt'
                if cmake in names and any(n.encode() not in archive.read(cmake) for n in
                    ('runtime/src/at1_native_resources.cpp',
                     *(('runtime/src/at1_resource_package.cpp',) if 'at1_resource_package.cpp' in archived_slice_files else ()),
                     *(('runtime/src/at1_resource_file.cpp',) if 'at1_resource_file.cpp' in archived_slice_files else ()),
                     'runtime/src/at1_native_lzr.cpp','runtime/src/at1_native_strings.cpp','runtime/src/at1_native_memory.cpp',
                     'runtime/src/at1_native_music.cpp','runtime/src/iop/native_adx.cpp',
                     'runtime/src/iop/native_lossless_music.cpp','runtime/src/iop/native_lossless_game.cpp')):
                    fail('native slice CMake consumer missing')
            else:
                record = provenance.get('native_slices')
                if not isinstance(record,dict) or set(record)!={'format','resource','audio','decoder_sources'} or record['format']!='at1-native-slices-v1':
                    fail('native slice producer inventory missing')
                if set(record.get('decoder_sources',{}))!=set(ADX_SOURCES) or any(
                    record['decoder_sources'][n].get('sha256')!=bound[n] for n in ADX_SOURCES):
                    fail('native ADX producer binding mismatch')
                previous = None
                for mode,filename in SLICE_RECEIPTS.items():
                    member = 'diagnostics/build/'+filename
                    required.add(member)
                    hook = record.get(mode)
                    stem = 'at1_native_resources' if mode=='resource' else 'at1_native_music'
                    adapters = {'native/'+stem+ext: canonical['native/'+stem+ext] for ext in ('.hpp','.cpp')}
                    if mode=='audio':
                        for name in ('at1_audio_contract.hpp','at1_audio_trace.hpp','at1_audio_loop_contract.hpp','at1_audio_guest_read.inc','at1_audio_trace.inc',
                                     'at1_audio_replacement.inc','at1_audio_loop.inc','at1_audio_adx.inc'):
                            adapters['native/'+name] = canonical['native/'+name]
                        if 'at1_audio_codec.hpp' in archived_slice_files:
                            adapters['native/at1_audio_codec.hpp'] = canonical['native/at1_audio_codec.hpp']
                    if mode=='resource':
                        for name in SLICE_OPTIONAL_FILES.intersection(archived_slice_files):
                            adapters['native/' + name] = canonical['native/' + name]
                        adapters['native/at1_scene_registry.hpp'] = canonical['native/at1_scene_registry.hpp']
                        adapters['native/at1_scene_capture.hpp'] = canonical['native/at1_scene_capture.hpp']
                        adapters['native/at1_scene_provenance.hpp'] = canonical['native/at1_scene_provenance.hpp']
                        for name in ('at1_hse_owner_epoch.hpp','at1_hse_actor_session.hpp','at1_hse_owner_layout.hpp','at1_hse_source_signatures.hpp','at1_hse_hook_contexts.hpp','at1_hse_register_bridge.hpp','at1_hse_source_calls.hpp','at1_hse_owner_hooks.hpp','at1_hse_owner_observation.hpp','at1_hse_provisional_ranges.hpp','at1_hse_dma_hooks.hpp','at1_model_resource.hpp','at1_model_sha256.hpp','at1_model_resource_hooks.hpp'):
                            adapters['native/'+name]=canonical['native/'+name]
                        if 'at1_hse_source_adapter.hpp' in archived_slice_files:
                            adapters['native/at1_hse_source_adapter.hpp'] = canonical['native/at1_hse_source_adapter.hpp']
                        adapters.update({'native/'+stem+ext: canonical['native/'+stem+ext]
                                         for stem in ('at1_native_lzr', 'at1_native_strings', 'at1_native_memory')
                                         for ext in ('.hpp', '.cpp')})
                        # Optional observer tools follow this PLAYER's roster;
                        # fastboot was already shipped before it became a new
                        # resource adapter pin, so membership alone is not enough.
                        observer = 'tools/instrument_battle_pointer_units.py' in tools
                        inputs = tuple(name for name in resource_helper.BUILD_INPUTS
                                       if (name != 'tools/instrument_scene_units.py' or name in tools)
                                       and (name != 'native/at1_resource_package.cpp' or 'at1_resource_package.cpp' in archived_slice_files)
                                       and (name not in ('native/at1_resource_file.hpp','native/at1_resource_file.cpp') or name.removeprefix('native/') in archived_slice_files)
                                       and (name.removeprefix('native/') not in SLICE_OPTIONAL_FILES
                                            or name.removeprefix('native/') in archived_slice_files)
                                       and (observer or name not in resource_helper.SCENE_OBSERVER_INPUTS))
                        adapters.update({name: canonical[name] if name.startswith('native/') else tools[name]['sha256']
                                         for name in (*inputs,*(name for name in resource_helper.DISC_INPUTS if name in tools),
                                                      *edited_resource_tools(resource_manifest['package']),*selected)})
                    if (not isinstance(hook,dict) or set(hook)!={'script','receipt','adapter_sources'}
                            or hook.get('script')!=tools['tools/instrument_'+mode+'_units.py']
                            or hook.get('adapter_sources')!=adapters or manifest['files'].get(member)!=hook.get('receipt')):
                        fail('native slice archive producer binding mismatch: '+mode)
                    if member not in names: continue
                    transform = json.loads(archive.read(member))
                    if (transform.get('format')!=('at1-resource-aot-output-v1' if mode=='resource' else 'at1-audio-native-block-v8')
                            or transform.get('instrumenter_sha256')!=hook['script']['sha256']
                            or transform.get('adapter_sources')!=adapters
                            or transform.get('input',{}).get('elf_sha256')!=provenance.get('accepted_elf_sha256')
                            or (not resource_hook_roster(transform.get('hooks'), archived_slice_files) if mode=='resource'
                                else len(transform.get('hooks',{}))!=37)
                            or (previous is not None and transform.get('input',{}).get('files')!=previous)):
                        fail('native slice archive transform receipt mismatch: '+mode)
                    previous = {**transform['files'],filename:manifest['files'][member]['sha256']}
        verify_texture_labels(archive, manifest, names, required, previous)
        hd = 'native_hd' in provenance or HD_SAMPLING_SOURCE in canonical or any(
            public in canonical or public in names or staged in bound
            or 'upstream/runtime/' + staged in names for public, staged in HD_NATIVE_SOURCES.items()
            if '/at1_hd_' in public)
        if hd:
            hd_public = {*HD_NATIVE_SOURCES, HD_SAMPLING_SOURCE}
            if any(not isinstance(canonical.get(n), str) or not SHA.fullmatch(canonical[n]) for n in hd_public):
                fail('archive native HD canonical source inventory missing')
            expected_hd = {'environment': 'PS2_NATIVE_TEXTURES', 'backend': 'native-wgpu',
                           'source_files': {n: canonical[n] for n in hd_public}}
            if manifest['kind'] == 'player' and provenance.get('native_hd') != expected_hd:
                fail('archive native HD producer/source mismatch')
            if any(bound.get(staged) != canonical[public] for public, staged in HD_NATIVE_SOURCES.items()):
                fail('archive native HD canonical/runtime source binding mismatch')
            notice = 'licenses/runtime/xxhash-LICENSE.txt'
            required.add(notice)
            if manifest['kind'] == 'source':
                required |= hd_public | {'upstream/runtime/' + n for n in HD_NATIVE_SOURCES.values()}
                shader = 'upstream/runtime/runtime/src/gs/gpu/gs.wgsl'
                required.add(shader)
                for public, staged in HD_NATIVE_SOURCES.items():
                    for member in (public, 'upstream/runtime/' + staged):
                        if member in names and manifest['files'][member]['sha256'] != canonical[public]:
                            fail('archive native HD source binding mismatch: ' + member)
                if HD_SAMPLING_SOURCE in names:
                    if manifest['files'][HD_SAMPLING_SOURCE]['sha256'] != canonical[HD_SAMPLING_SOURCE]:
                        fail('archive native HD sampling binding mismatch')
                    code = archive.read(HD_SAMPLING_SOURCE).strip()
                    if shader in names and (not code or archive.read(shader).count(code) != 1):
                        fail('archive native HD embedded sampler mismatch')
                cmake = 'upstream/runtime/CMakeLists.txt'
                if cmake in names and b'runtime/src/gs/gpu/at1_hd_textures.cpp' not in archive.read(cmake):
                    fail('archive native HD CMake consumer missing')
                header = 'native/at1_hd_xxhash.h'
                if notice in names and header in names:
                    data = archive.read(header)
                    end = data.find(b'*/')
                    if end < 0 or archive.read(notice) != data[:end + 2] + b'\n':
                        fail('archive xxHash notice/source mismatch')
            if notice in names and not all(value in archive.read(notice) for value in
                                          (b'xxHash', b'BSD 2-Clause License', b'Copyright', b'AS IS')):
                fail('archive xxHash BSD notice missing or incomplete')
        hooks = manifest['provenance'].get('name_text_hooks')
        if 'name_text_hooks' in manifest['provenance']:
            if not isinstance(hooks, dict) or not isinstance(hooks.get('script'), dict):
                fail('invalid archive name_text_hooks metadata')
            script = hooks['script']
            if (set(script) != {'size', 'sha256'} or not isinstance(script['size'], int) or script['size'] < 0
                    or not isinstance(script['sha256'], str) or not SHA.fullmatch(script['sha256'])):
                fail('invalid archive name_text_hooks script binding')
            staged = hooks.get('staged_module_sources')
            if not isinstance(staged, dict) or set(staged) != {runtime_native_path(n) for n in NAME_NATIVE_FILES}:
                fail('archive name_text_hooks staged_module_sources inventory mismatch')
            for name in NAME_NATIVE_FILES:
                staged_path = runtime_native_path(name)
                expected = staged[staged_path]
                if (not isinstance(expected, str) or not SHA.fullmatch(expected)
                        or expected != verified_source_files(manifest['provenance']['runtime_source']).get(staged_path)
                        or expected != manifest['provenance'].get('canonical_native_sources', {}).get('native/' + name)):
                    fail('archive name_text_hooks canonical/runtime source binding mismatch: ' + staged_path)
        if not required <= names:
            fail('required archive inventory missing: ' + ', '.join(sorted(required - names)))
        # ZipExtFile verifies the stored CRC on EOF. The manifest was read in
        # full above; the loop below drains every other member. A separate
        # testzip() would inflate the entire multi-gigabyte install a second time.
        logical_hash = hashlib.sha256()
        # ZIP order is unrelated to disc order. Hash extents first in layout
        # order, reconstructing the logical hash without materializing the ISO.
        children = {prefix + child for prefix, bank in split_components.values() for child in bank.files}
        for name in dict.fromkeys((*component_extents, *manifest['files'])):
            if name in children:
                continue  # consumed during the virtual extent's single pass below
            if name in split_components:
                prefix, bank = split_components[name]
                receipt = bank.verify(lambda child, _: archive.open(prefix + child), logical_hash)
                for row in receipt['files']:
                    child = prefix + row['path']
                    if manifest['files'][child] != {'size': row['size'], 'sha256': row['sha256']}:
                        fail('archive content hash mismatch: ' + child)
                continue
            expected = manifest['files'][name]
            h = hashlib.sha256()
            with archive.open(name) as stream:
                for chunk in iter(lambda: stream.read(4 << 20), b''):
                    h.update(chunk)
                    if name in component_extents:
                        logical_hash.update(chunk)
            if {'size': archive.getinfo(name).file_size, 'sha256': h.hexdigest()} != expected:
                fail('archive content hash mismatch: ' + name)
        if source_sha is not None and logical_hash.hexdigest() != source_sha:
            fail('component game-data archive logical SHA-256 mismatch')
    return {'kind': manifest['kind'], 'files': len(names), 'sha256': digest(path), 'size': path.stat().st_size,
            'membership_crc_sha256_verified': True, 'provenance': manifest['provenance']}


def export(args) -> dict:
    destination = args.destination.absolute()
    if destination.exists() or destination.is_symlink():
        fail('refusing to overwrite destination: ' + str(destination))
    if destination.suffix.lower() != '.zip' or not destination.parent.is_dir():
        fail('destination must be a new .zip in an existing directory')
    for root in (args.project, args.runtime_source, args.gs_source, args.runtime_build, args.gs_build, args.launcher_build,
                 getattr(args, 'game_data', None),
                 getattr(args, 'native_resources', None), getattr(args, 'texture_localization', None),
                 getattr(args, 'loose_resources', None), getattr(args, 'bundled_art', None),
                 args.wgpu_notices, args.sdl_root, args.mingw_root):
        if root is not None and destination.resolve().is_relative_to(root.resolve()):
            fail('destination must be outside input trees')
    payload, manifest = prepare(args)
    if args.check:
        return {'status': 'checked-only', 'kind': manifest['kind'], 'files': len(payload.files) + 1,
                'manifest_sha256': hashlib.sha256(json.dumps(manifest, sort_keys=True).encode()).hexdigest(),
                'dependencies': manifest['dependencies'], 'provenance': manifest['provenance'], 'archive_created': False}
    if not os.environ.get('AGENT_OUT_DIR') or not os.environ.get('AGENT_RUN_DIR'):
        fail('run export through agent-storage (AGENT_OUT_DIR/AGENT_RUN_DIR required)')
    # No unpacked staging tree. Only a temporary archive plus the final archive.
    temporary = None
    created = False
    try:
        with tempfile.NamedTemporaryFile(dir=os.environ['AGENT_OUT_DIR'], suffix='.zip', delete=False) as stream:
            temporary = Path(stream.name)
        with zipfile.ZipFile(temporary, 'w', compression=zipfile.ZIP_DEFLATED, compresslevel=6, allowZip64=True) as archive:
            for name, value in sorted(payload.files.items()):
                info = zipfile.ZipInfo(name, date_time=(2020, 1, 1, 0, 0, 0))
                info.compress_type = zipfile.ZIP_DEFLATED
                if name.startswith('game-data/') and name != 'game-data/fonts.at1res':
                    # Encoded game archives/video dominate this large payload;
                    # fast compression avoids spending the iteration on ZIP CPU.
                    info._compresslevel = 1
                mode = 0o755 if isinstance(value, Path) and value.stat().st_mode & 0o111 else 0o644
                info.external_attr = (stat.S_IFREG | mode) << 16
                with archive.open(info, 'w', force_zip64=True) as output:
                    if isinstance(value, Path):
                        with value.open('rb') as source:
                            shutil.copyfileobj(source, output, 4 << 20)
                    elif isinstance(value, ComponentSlice):
                        value.copy_to(output)
                    else:
                        output.write(value)
            archive.writestr('package-manifest.json', json.dumps(manifest, ensure_ascii=False, sort_keys=True, indent=2) + '\n')
        verified = verify_archive(temporary)
        # Re-discover names and re-hash all sources/receipts after ZIP generation.
        if prepare(args)[1] != manifest:
            fail('source/payload/receipt changed during export')
        with destination.open('xb') as output:
            created = True
            with temporary.open('rb') as source:
                shutil.copyfileobj(source, output, 4 << 20)
            output.flush()
            os.fsync(output.fileno())
        if digest(destination) != verified['sha256']:
            fail('published archive readback mismatch')
        return {'status': 'exported', 'archive': str(destination), **verified,
                'game_launched': False, 'deck_proton_tested': False}
    except BaseException:
        if created:
            destination.unlink()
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
    p.add_argument('--native-only', action='store_true', help='omit external PCSX2 GS inputs/payload from PLAYER or SOURCE; native renderer remains required')
    p.add_argument('--project', type=Path, default=PROJECT)
    p.add_argument('--runtime-source', type=Path)
    p.add_argument('--gs-source', type=Path)
    p.add_argument('--runtime-binding', type=Path)
    p.add_argument('--gs-binding', type=Path)
    p.add_argument('--runtime-build', type=Path)
    p.add_argument('--gs-build', type=Path)
    p.add_argument('--launcher-build', type=Path)
    p.add_argument('--embedded-player', action='store_true',
                   help='native-only PLAYER with embedded Windows startup; ArTonelico.exe is the only executable')
    p.add_argument('--mingw-root', type=Path, help='existing llvm-mingw distribution root, for license texts only')
    p.add_argument('--sdl-root', type=Path, help='existing SDL2 devel root, for SDL.h license only')
    p.add_argument('--wgpu-notices', type=Path, help='reviewed LICENSE.MIT, LICENSE.APACHE, NOTICE plus third-party notices')
    p.add_argument('--game-data', type=Path,
                   help='native PLAYER only: bundle a validated disc.at1layout tree; retail RPK and music ship as named files')
    p.add_argument('--loose-resources', type=Path, help='PLAYER: directory produced by export_loose_resources.py from the retail title/battle roots')
    p.add_argument('--native-resources-layout', choices=('blob','directory'), default='blob', help='PLAYER resource storage; compiled binding unchanged')
    p.add_argument('--native-resources', type=Path, help='optional imported fonts.at1res directory, separately bound native-resource asset; PLAYER only')
    p.add_argument('--texture-localization', type=Path, help='optional native RU texture-localization.json + textures/*.dds; PLAYER only, not coverage certification')
    p.add_argument('--bundled-art', type=Path,
                   help='native PLAYER: validated HD art manifest and DDS, selected by relative textures=HD-Art; conflicts with --textures')
    p.add_argument('--textures', help='PLAYER only: texture path in archived INI; NEVER reads/copies the pack')
    p.add_argument('--renderer', choices=['native', 'pcsx2'], help='PLAYER only: explicit archived renderer; use native with --textures for own WGPU HD')
    p.add_argument('--ru-opening-package', type=Path, help='PLAYER only: explicit AT1RU03 package; requires --ru-ui-package')
    p.add_argument('--ru-ui-package', type=Path, help='PLAYER only: explicit AT1UI01 package; requires --ru-opening-package')
    p.add_argument('--ru-opening-edits', type=Path, help='PLAYER only: UTF-8 AT1TEXT1 editable replacements bound to --ru-opening-package')
    p.add_argument('--ru-battle-text', type=Path, help='native PLAYER: editable AT1BATTLE1 text, requires --native-labels-package and both RU packages')
    p.add_argument('--native-labels-package', type=Path,
                   help='optional compiled .at1labels, PLAYER with both RU packages and texture_label_hooks producer; no font file required')
    p.add_argument('--destination', type=Path, help='new ZIP outside all input directories; parent must exist')
    p.add_argument('--check', action='store_true', help='preflight all bindings/dependencies; no files written')
    return p


def main(argv=None) -> int:
    p = parser()
    args = p.parse_args(argv)
    try:
        if not args.player and (args.textures is not None or args.renderer is not None or args.game_data is not None):
            fail('--textures/--renderer/--game-data are PLAYER-only, never SOURCE customization')
        validate_ru_options(args)
        if args.bundled_art is not None and not args.player:
            fail('--bundled-art is PLAYER-only')
        if args.embedded_player and (not args.player or not args.native_only or args.launcher_build is not None):
            fail('--embedded-player requires native-only PLAYER without --launcher-build')
        if args.verify:
            if args.native_only:
                fail('--native-only selects an export, not a verifier override')
            result = verify_archive(args.verify)
        else:
            required = ['runtime_source', 'destination']
            if not args.native_only:
                required.append('gs_source')
            if args.player:
                required += ['runtime_build', 'mingw_root', 'sdl_root', 'wgpu_notices']
                if not args.embedded_player:
                    required.append('launcher_build')
                if not args.native_only:
                    required.append('gs_build')
            for key in required:
                if getattr(args, key) is None:
                    fail('required --' + key.replace('_', '-'))
            args.project = args.project.resolve(strict=True)
            args.runtime_binding = args.runtime_binding or args.project / 'config/runtime-text-binding.json'
            if not args.native_only:
                args.gs_binding = args.gs_binding or args.project / 'config/gs-portable-source-binding.json'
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








