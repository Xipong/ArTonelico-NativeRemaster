#!/usr/bin/env python3
"""Version-bound resource loader data and deterministic C++ manifest emission.

Profiles are reviewed build inputs, not runtime-modifiable configuration. A new
package can be selected only by generating a header from its producer receipt
and rebuilding; runtime never trusts a digest supplied alongside an unknown blob.
"""
from __future__ import annotations
import argparse
import json
from pathlib import Path
import re
import struct
import artonelico_resources as ar
from game_source_bindings import ElfImage
from native_sources import DISC_READ_RUNTIME_ADAPTERS

DEFAULT_PROFILE = Path(__file__).resolve().parents[1] / 'config/native-resource-profile.json'
HEADER = struct.Struct('<8s10I32s32s16s')
ROW = struct.Struct('<64s64s6I32s32s8s')
MAX_PACKAGE_BYTES = 128 << 20
MAX_ASSET_BYTES = 16 << 20
MAX_ASSETS = 65536
RAM_BYTES = 32 << 20
BUILD_INPUTS = (
    'native/at1_resource_manifest.hpp', 'tools/build_native_resources.py',
    'native/at1_resource_identity.hpp', 'native/at1_resource_package.hpp', 'native/at1_resource_package.cpp', 'native/at1_resource_file.hpp', 'native/at1_resource_file.cpp',
    'tools/artonelico_resources.py', 'tools/at1_lzr.py', 'tools/asset_registry.py', 'tools/at1_tim2.py',
    'tools/aot_stage.py', 'tools/resource_profile.py', 'tools/game_source_bindings.py', 'tools/native_sources.py',
    'tools/instrument_scene_units.py', 'tools/instrument_field_rooms.py', 'tools/instrument_display_units.py', 'tools/instrument_hip_texture_units.py', 'tools/instrument_native_capture_units.py',
    'tools/instrument_battle_targets.py',
    'tools/instrument_battle_initiative.py',
    'tools/instrument_battle_admission.py', 'tools/instrument_battle_effect_identity.py',
    'tools/instrument_battle_pointer_units.py', 'tools/instrument_fastboot_units.py', 'tools/input_source_profiles.py',
    'config/native-resource-profile.json',
)
SCENE_OBSERVER_INPUTS = ('tools/instrument_battle_pointer_units.py', 'tools/instrument_fastboot_units.py',
                         'tools/input_source_profiles.py')


DISC_INPUTS = ('tools/at1_iso_root.py', 'tools/install_rpk_assets.py', 'tools/asset_filesystem.py')


EDIT_INPUTS = ('tools/edit_native_resources.py',)
RESOURCE_PROJECT_ADAPTERS = (
    'native/at1_native_resources.hpp', 'native/at1_native_resources.cpp',
    'native/at1_event_script.hpp', 'native/at1_event_script.cpp', 'native/at1_event_executor.cpp',
    'native/at1_event_state.hpp', 'tools/instrument_event_waits.py',
    'native/at1_archive_io.hpp', 'native/at1_archive_io.cpp', 'native/at1_movie_read_source.hpp',
    'native/at1_native_lzr.hpp', 'native/at1_native_lzr.cpp',
    'native/at1_leaf_wallet.hpp',
    'native/at1_native_strings.hpp', 'native/at1_native_strings.cpp',
    'native/at1_native_memory.hpp', 'native/at1_native_memory.cpp',
    'native/at1_field_grid.hpp', 'native/at1_field_collision.hpp', 'native/at1_field_collision_source.hpp',
    'native/at1_field_support.hpp',
    'native/at1_room_objects.hpp', 'native/at1_room_objects_source.hpp', 'tools/instrument_room_objects.py',
    'native/at1_room_volume_index.hpp',
    'native/at1_room_geometry.hpp', 'tools/instrument_room_geometry.py',
    'native/at1_room_tick.hpp', 'native/at1_room_tick_source.hpp', 'tools/instrument_room_tick.py',
    'native/at1_field_movement.hpp', 'native/at1_field_movement_source.hpp', 'native/at1_field_volumes.hpp',
    'tools/instrument_field_movement.py',
    'native/at1_event_vm.hpp', 'native/at1_display_resources.hpp', 'native/at1_native_capture.hpp',
    'native/at1_scene_registry.hpp', 'native/at1_scene_capture.hpp', 'native/at1_actor_projection.hpp',
    'native/at1_field_interaction.hpp', 'native/at1_scene_lists.hpp',
    'native/at1_battle_targets.hpp', 'native/at1_battle_targets_source.hpp',
    'native/at1_battle_initiative.hpp', 'native/at1_battle_initiative_source.hpp',
    'native/at1_battle_admission.hpp', 'native/at1_battle_admission_source.hpp',
    'native/at1_surface_resources.hpp', 'native/at1_hse_owner_epoch.hpp', 'native/at1_sha256.hpp',
)
RESOURCE_RUNTIME_ADAPTERS = ('upstream/runtime/runtime/include/at1_scene_source.hpp',
                             'upstream/runtime/runtime/include/at1_field_rooms.hpp',
                             'upstream/runtime/runtime/include/at1_qmap_material.hpp',
                             'upstream/runtime/runtime/include/at1_room_qmap.hpp',
                             'upstream/runtime/runtime/include/at1_qmap_records.hpp',
                             'upstream/runtime/runtime/include/source_memory_revision.hpp',
                             'upstream/runtime/runtime/include/at1_display_source.hpp',
                             'upstream/runtime/runtime/include/at1_native_capture_source.hpp',
                             'upstream/runtime/runtime/include/at1_ui_texture_source.hpp',
                             'upstream/runtime/runtime/include/at1_hip_textures.hpp',
                             'upstream/runtime/runtime/include/at1_hip_scene.hpp',
                             'upstream/runtime/runtime/include/at1_scene_fade.hpp',
                             'upstream/runtime/runtime/include/at1_screen_material_source.hpp',
                             'upstream/runtime/engine/event.cpp',
                             'upstream/runtime/engine/include/at1/event.hpp',
                             *('upstream/runtime/' + name for name in DISC_READ_RUNTIME_ADAPTERS))


def build_inputs(project):
    edited = ((Path(project) / 'config/native-resource-package.json').exists() and
              selected_package(project)['format'] == 'at1-native-resources-edited-v1')
    # The single native profile always consumes scene observers, split resource
    # implementations and offline disc importers. Source text cannot downgrade
    # that producer inventory to a historical standalone implementation.
    return (*BUILD_INPUTS, *(EDIT_INPUTS if edited else ()), *DISC_INPUTS)


def uint(value, name, *, nonzero=False):
    if type(value) is not int or not (int(nonzero) <= value <= 0xffffffff):
        raise ValueError('invalid resource profile integer: ' + name)
    return value


def hash256(value, name):
    if not isinstance(value, str) or re.fullmatch('[0-9a-f]{64}', value) is None:
        raise ValueError('invalid resource profile SHA-256: ' + name)
    return value


def fields(value, required, optional=(), *, label):
    if (not isinstance(value, dict) or not set(required) <= set(value) or
            set(value) - set(required) - set(optional)):
        raise ValueError(label + ': unexpected/missing fields')


def load_profile(path=DEFAULT_PROFILE):
    path = Path(path)
    if not 1 <= path.stat().st_size <= 128 << 10:
        raise ValueError('resource profile size bound')
    profile = ar.load_json(path)  # rejects duplicate fields, including nested ones
    validate_profile(profile)
    return profile


def validate_profile(profile):
    fields(profile, ('schema', 'id', 'elf_sha256', 'elf_size', 'fp_descriptors',
                     'loader', 'default_package', 'evidence'), label='resource profile')
    if type(profile['schema']) is not int or profile['schema'] != 1:
        raise ValueError('unsupported resource profile schema')
    if not isinstance(profile['id'], str) or re.fullmatch('[a-z0-9][a-z0-9-]{0,95}', profile['id']) is None:
        raise ValueError('invalid resource profile ID')
    hash256(profile['elf_sha256'], 'elf_sha256')
    uint(profile['elf_size'], 'elf_size', nonzero=True)
    if not 52 <= profile['elf_size'] <= 64 << 20:
        raise ValueError('resource profile ELF size bound')
    fp = profile['fp_descriptors']
    fields(fp, ('address', 'count'), label='FP descriptors')
    uint(fp['address'], 'FP descriptor address', nonzero=True)
    uint(fp['count'], 'FP descriptor count', nonzero=True)
    if fp['count'] > MAX_ASSETS or fp['address'] % 4 or fp['address'] + fp['count'] * 12 > RAM_BYTES:
        raise ValueError('FP descriptor bounds/alignment')
    loader = profile['loader']
    fields(loader, ('instruction_words', 'frame_bytes', 'stack_guard_bytes',
                    'saved_caller_offset', 'minimum_allocation', 'owner',
                    'loader_start', 'loader_end', 'allocator_start', 'allocator_end',
                    'continuation', 'epilogue', 'loader_entry', 'allocator_entry',
                    'continuation_entry', 'loader_sha256', 'allocator_sha256'), label='resource loader')
    if not isinstance(loader['owner'], str) or re.fullmatch(r'unit_[0-9A-F]{4}\.cpp', loader['owner']) is None:
        raise ValueError('invalid resource AOT owner')
    for key in ('loader_start', 'loader_end', 'allocator_start', 'allocator_end', 'continuation', 'epilogue'):
        uint(loader[key], key, nonzero=True)
        if loader[key] % 4 or loader[key] + 4 > RAM_BYTES:
            raise ValueError('resource AOT address bounds/alignment: ' + key)
    if not (loader['loader_start'] < loader['continuation'] < loader['epilogue'] < loader['loader_end'] and
            loader['allocator_start'] < loader['allocator_end'] and
            (loader['allocator_end'] <= loader['loader_start'] or loader['loader_end'] <= loader['allocator_start'])):
        raise ValueError('resource AOT source spans/continuations overlap or escape')
    entries = []
    for key in ('loader_entry', 'allocator_entry', 'continuation_entry'):
        entries.append(uint(loader[key], key))
        if loader[key] >= 4096:
            raise ValueError('resource AOT entry exceeds unit dispatch table')
    if len(set(entries)) != 3:
        raise ValueError('duplicate resource AOT entry')
    for key in ('loader_sha256', 'allocator_sha256'):
        hash256(loader[key], key)
    if not isinstance(loader['instruction_words'], list) or len(loader['instruction_words']) != 4:
        raise ValueError('resource loader requires four verified instruction seams')
    addresses = set()
    for pair in loader['instruction_words']:
        if not isinstance(pair, list) or len(pair) != 2:
            raise ValueError('invalid resource instruction pair')
        address, word = pair
        uint(address, 'instruction address', nonzero=True)
        uint(word, 'instruction word')
        if address & 3 or address + 4 > RAM_BYTES or address in addresses:
            raise ValueError('duplicate/unaligned/out-of-bounds resource instruction address')
        addresses.add(address)
    if [pair[0] for pair in loader['instruction_words']] != [loader[key] for key in
            ('loader_start', 'allocator_start', 'continuation', 'epilogue')]:
        raise ValueError('resource AOT seams do not match instruction bindings')
    for key in ('frame_bytes', 'stack_guard_bytes', 'saved_caller_offset', 'minimum_allocation'):
        uint(loader[key], key, nonzero=True)
    if (loader['frame_bytes'] & 15 or loader['stack_guard_bytes'] & 15 or
            not loader['frame_bytes'] < loader['stack_guard_bytes'] <= RAM_BYTES or
            loader['saved_caller_offset'] & 3 or
            loader['saved_caller_offset'] + 4 > loader['frame_bytes'] or
            loader['minimum_allocation'] >= RAM_BYTES):
        raise ValueError('invalid resource loader frame/memory ABI')
    instruction = loader['instruction_words'][0][1]
    if instruction & 0xffff0000 != 0x27bd0000 or 0x10000 - (instruction & 0xffff) != loader['frame_bytes']:
        raise ValueError('loader frame does not match source addiu sp instruction')
    evidence = profile['evidence']
    if (not isinstance(evidence, list) or not evidence or len(evidence) > 32 or
            any(not isinstance(item, str) or not item or len(item) > 4096 for item in evidence)):
        raise ValueError('resource profile requires bounded evidence')
    default = profile['default_package']
    fields(default, ('format', 'elf_sha256', 'pack_sha256', 'blob_sha256', 'blob_bytes',
                     'asset_count', 'root_ordinal', 'root_name', 'root_sector',
                     'root_size', 'root_table_offset', 'inner_elf_offset'), label='default resource package')
    uint(default['root_table_offset'], 'root table offset')
    if default['root_table_offset'] % 4 or default['root_table_offset'] + 12 > profile['elf_size']:
        raise ValueError('default root table bounds/alignment')
    package_binding(default, profile)


def validate_elf(data, profile):
    validate_profile(profile)
    if len(data) != profile['elf_size'] or ar.digest(data) != profile['elf_sha256']:
        raise ValueError('unsupported ELF size/SHA-256 resource profile')
    image = ElfImage(data)
    if image.memory_end != profile['loader']['minimum_allocation']:
        raise ValueError('resource heap boundary differs from ELF PT_LOAD memory end')
    for address, expected in profile['loader']['instruction_words']:
        if image.u32(address) != expected:
            raise ValueError('resource loader instruction binding drift')
    image.offset(profile['fp_descriptors']['address'], profile['fp_descriptors']['count'] * 12)
    return image


def header(receipt):
    return HEADER.pack(b'AT1RES01', 1, receipt['asset_count'], ROW.size, HEADER.size,
        HEADER.size + ROW.size * receipt['asset_count'], receipt['blob_bytes'],
        receipt['root_ordinal'], receipt['root_sector'], receipt['root_size'],
        receipt['inner_elf_offset'], bytes.fromhex(receipt['elf_sha256']),
        bytes.fromhex(receipt['pack_sha256']), bytes(16))


def row_bytes(row):
    # Existing binary format admits printable ASCII names only.
    for key in ('original', 'logical'):
        if any(not 32 <= ord(c) <= 126 for c in row[key]):
            raise ValueError('resource name encoding')
    return ROW.pack(row['original'].encode('ascii'), row['logical'].encode('ascii'),
        row['ordinal'], row['sector'], row['compressed_size'], row['decoded_size'],
        row['payload_offset'], 0, bytes.fromhex(row['compressed_sha256']),
        bytes.fromhex(row['sha256']), bytes(8))


def package_binding(receipt, profile):
    fields(receipt, ('format', 'elf_sha256', 'pack_sha256', 'blob_sha256', 'blob_bytes',
                     'asset_count', 'root_ordinal', 'root_name', 'root_sector', 'root_size',
                     'inner_elf_offset'),
           ('root_table_offset', 'rpk_bytes_read', 'assets', 'scope', 'producer_sha256',
            'resource_profile_sha256', 'edit_provenance', 'source_read'), label='resource package receipt')
    if receipt['format'] not in ('at1-native-font-resources-v1', 'at1-native-resources-v1', 'at1-native-resources-edited-v1'):
        raise ValueError('unsupported resource receipt format')
    for key in ('elf_sha256', 'pack_sha256', 'blob_sha256'):
        hash256(receipt[key], key)
    if receipt['elf_sha256'] != profile['elf_sha256']:
        raise ValueError('package/profile ELF binding mismatch')
    count = receipt['asset_count']
    if type(count) is not int or not (1 <= count <= MAX_ASSETS):
        raise ValueError('invalid package asset count')
    for key in ('blob_bytes', 'root_ordinal', 'root_sector', 'root_size', 'inner_elf_offset'):
        uint(receipt[key], key, nonzero=key in ('blob_bytes', 'root_size'))
    if not (HEADER.size + count * ROW.size < receipt['blob_bytes'] <= MAX_PACKAGE_BYTES):
        raise ValueError('invalid package byte bound')
    ar.safe_name(receipt['root_name'])
    if not receipt['root_name'].endswith('.fp') or receipt['root_size'] > MAX_PACKAGE_BYTES:
        raise ValueError('unsupported FP root name/size')
    if 'source_read' in receipt:
        source = receipt['source_read']
        fields(source, ('format', 'iso_logical_offset', 'bytes_read',
                        'boot_matches_verified_elf',
                        'whole_disc_sha256_verified'), label='bounded native disc evidence')
        if (source['format'] != 'retail-iso-range-v1'
                or source['boot_matches_verified_elf'] is not True
                or source['whole_disc_sha256_verified'] is not False):
            raise ValueError('invalid bounded native disc verification scope')
        uint(source['iso_logical_offset'], 'ISO logical offset')
        uint(source['bytes_read'], 'bounded FP bytes', nonzero=True)
        if (source['bytes_read'] != receipt['root_size']
                or source['iso_logical_offset'] < receipt['root_sector'] * 2048
                or source['iso_logical_offset'] % 2048):
            raise ValueError('bounded native disc source extent mismatch')
    if receipt['inner_elf_offset'] % 4 or receipt['inner_elf_offset'] + count * 12 > profile['elf_size']:
        raise ValueError('resource member table bounds/alignment')
    if 'root_table_offset' in receipt:
        uint(receipt['root_table_offset'], 'root table offset')
        if receipt['root_table_offset'] % 4 or receipt['root_table_offset'] + 12 > profile['elf_size']:
            raise ValueError('resource root table bounds/alignment')
    if 'rpk_bytes_read' in receipt and (type(receipt['rpk_bytes_read']) is not int or
                                       receipt['rpk_bytes_read'] != receipt['root_size']):
        raise ValueError('resource source read extent mismatch')
    for key in ('producer_sha256', 'resource_profile_sha256'):
        if key in receipt:
            hash256(receipt[key], key)
    if 'scope' in receipt and (not isinstance(receipt['scope'], str) or not 1 <= len(receipt['scope']) <= 4096):
        raise ValueError('invalid package scope')
    if receipt['format'] in ('at1-native-resources-v1', 'at1-native-resources-edited-v1') and 'assets' not in receipt:
        raise ValueError('new package receipt requires indexed assets')
    if 'assets' in receipt:
        rows = receipt['assets']
        if not isinstance(rows, list) or len(rows) != count:
            raise ValueError('resource receipt asset count mismatch')
        end, source_end, last_ordinal, seen = HEADER.size + count * ROW.size, 0, -1, set()
        from asset_registry import asset_id
        for i, row in enumerate(rows):
            fields(row, ('ordinal', 'source_ordinal', 'asset_id', 'original', 'logical',
                         'sector', 'compressed_size', 'decoded_size', 'payload_offset',
                         'compressed_sha256', 'sha256', 'gpu'), label='resource receipt asset')
            for key in ('ordinal', 'source_ordinal', 'sector', 'compressed_size', 'decoded_size', 'payload_offset'):
                uint(row[key], key, nonzero=key in ('compressed_size', 'decoded_size'))
            for key in ('original', 'logical'):
                ar.safe_name(row[key])
                if len(row[key]) >= 64:
                    raise ValueError('resource receipt name exceeds fixed record bound')
            logical = row['logical']
            if (row['ordinal'] != i or row['source_ordinal'] <= last_ordinal or
                    row['source_ordinal'] >= MAX_ASSETS or
                    row['original'] != logical + '.lzr' or not logical.endswith('.tm2') or
                    logical.lower() in seen):
                raise ValueError('resource receipt identity/ordinal mismatch')
            if row['asset_id'] != asset_id(('RPK.BIN', receipt['root_name']), row['original']):
                raise ValueError('resource receipt source-coordinate identity mismatch')
            offset = row['sector'] * ar.SECTOR
            if (offset < source_end or offset + row['compressed_size'] > receipt['root_size'] or
                    not 16 <= row['decoded_size'] <= MAX_ASSET_BYTES or row['payload_offset'] != end):
                raise ValueError('resource receipt source/payload extent mismatch')
            for key in ('compressed_sha256', 'sha256'):
                hash256(row[key], key)
            if row['gpu'] != {'status': 'unresolved', 'keys': []}:
                raise ValueError('resource receipt must not infer GPU associations')
            seen.add(logical.lower())
            last_ordinal = row['source_ordinal']
            source_end = offset + row['compressed_size']
            end += row['decoded_size']
        if end != receipt['blob_bytes']:
            raise ValueError('resource receipt final payload extent mismatch')
    edited = receipt['format'] == 'at1-native-resources-edited-v1'
    if edited:
        evidence = receipt.get('edit_provenance')
        fields(evidence, ('format', 'baseline_blob_sha256', 'baseline_receipt_sha256',
                          'changes'), label='resource edit provenance')
        if evidence['format'] != 'at1-resource-edit-history-v1':
            raise ValueError('unsupported resource edit history')
        for key in ('baseline_blob_sha256', 'baseline_receipt_sha256'):
            hash256(evidence[key], key)
        changes = evidence['changes']
        if not isinstance(changes, list) or not 1 <= len(changes) <= count:
            raise ValueError('resource edit change count')
        previous = -1
        for change in changes:
            fields(change, ('ordinal', 'before_sha256', 'before_bytes', 'after_sha256',
                            'after_bytes'), label='resource edit change')
            ordinal = uint(change['ordinal'], 'edit ordinal')
            if not previous < ordinal < count:
                raise ValueError('resource edit duplicate/order/unknown ordinal')
            previous = ordinal
            for key in ('before_sha256', 'after_sha256'):
                hash256(change[key], key)
            for key in ('before_bytes', 'after_bytes'):
                uint(change[key], key, nonzero=True)
                if not 16 <= change[key] <= MAX_ASSET_BYTES:
                    raise ValueError('resource edit payload bounds')
            row = receipt['assets'][ordinal]
            if (change['after_sha256'] != row['sha256'] or
                    change['after_bytes'] != row['decoded_size'] or
                    change['before_sha256'] == change['after_sha256']):
                raise ValueError('resource edit history/payload mismatch')
    elif 'edit_provenance' in receipt:
        raise ValueError('original decode receipt must not carry edit provenance')
    return count


def manifest_header(receipt, profile):
    validate_profile(profile)
    count = package_binding(receipt, profile)
    loader = profile['loader']
    return f'''// Generated by tools/resource_profile.py; edit reviewed profile/producer receipt.
// Package hashes are build trust anchors, not untrusted sidecar assertions.
#pragma once
#include <cstdint>
#include <string_view>
namespace ps2::at1_native_resources {{
struct PackageBinding {{
    std::string_view elf_sha256, blob_sha256, source_sha256;
    std::uint32_t blob_bytes, asset_count, root_ordinal, root_sector,
                  root_bytes, member_table_offset;
    std::string_view root_name = {{}};
}};
struct LoaderBinding {{
    std::string_view elf_sha256;
    std::uint32_t frame_bytes, stack_guard_bytes, saved_caller_offset,
                  minimum_allocation;
}};
inline constexpr PackageBinding kResourcePackage{{
    "{receipt['elf_sha256']}",
    "{receipt['blob_sha256']}",
    "{receipt['pack_sha256']}",
    {receipt['blob_bytes']}u, {count}u, {receipt['root_ordinal']}u,
    {receipt['root_sector']}u, {receipt['root_size']}u, {receipt['inner_elf_offset']}u,
    {json.dumps(receipt['root_name'])}
}};
inline constexpr LoaderBinding kResourceLoader{{
    "{profile['elf_sha256']}",
    {loader['frame_bytes']}u, {loader['stack_guard_bytes']}u,
    {loader['saved_caller_offset']}u, {loader['minimum_allocation']}u
}};
inline constexpr std::uint32_t kMaximumResourceBytes = {MAX_PACKAGE_BYTES}u;
inline constexpr std::uint32_t kMaximumAssetBytes = {MAX_ASSET_BYTES}u;
inline constexpr std::uint32_t kMaximumResourceCount = {MAX_ASSETS}u;
}}
'''


def selected_package(project, profile=None):
    """Choose a reviewed build input, never a runtime sidecar trust assertion."""
    project = Path(project)
    profile = profile if profile is not None else load_profile(project / 'config/native-resource-profile.json')
    validate_profile(profile)
    path = project / 'config/native-resource-package.json'
    if not path.exists() and not path.is_symlink():
        return profile['default_package']
    if path.is_symlink() or not path.is_file() or not 1 <= path.stat().st_size <= 64 << 20:
        raise ValueError('selected resource receipt must be a bounded regular file')
    receipt = ar.load_json(path)
    package_binding(receipt, profile)
    if 'assets' not in receipt or 'producer_sha256' not in receipt:
        raise ValueError('selected resource package requires a complete producer receipt')
    if receipt.get('resource_profile_sha256') != ar.digest((project / 'config/native-resource-profile.json').read_bytes()):
        raise ValueError('selected resource package profile digest mismatch')
    return receipt


def validate_manifest(project):
    """Check the selected build header; return its source/profile/receipt pins.

    Explicit package selection requires installing its producer receipt and
    generated header together. Runtime never reads either JSON build input.
    """
    project = Path(project)
    profile = load_profile(project / 'config/native-resource-profile.json')
    receipt = selected_package(project, profile)
    header = project / 'native/at1_resource_manifest.hpp'
    if header.read_bytes() != manifest_header(receipt, profile).encode():
        raise ValueError('resource manifest differs from reviewed package/profile')
    paths = ['native/at1_resource_manifest.hpp', 'tools/resource_profile.py',
             'config/native-resource-profile.json']
    if (project / 'config/native-resource-package.json').exists():
        paths.append('config/native-resource-package.json')
    return {name: ar.digest((project / name).read_bytes()) for name in paths}


def adapter_sources(project, runtime=None):
    """Single build/instrument/export dependency inventory for the real loader."""
    project = Path(project)
    runtime = project / 'upstream/runtime' if runtime is None else Path(runtime)
    sources = validate_manifest(project)
    for name in (*build_inputs(project), *RESOURCE_PROJECT_ADAPTERS):
        sources[name] = ar.digest((project / name).read_bytes())
    for name in RESOURCE_RUNTIME_ADAPTERS:
        sources[name] = ar.digest((runtime / name.removeprefix('upstream/runtime/')).read_bytes())
    return sources


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--profile', type=Path, default=DEFAULT_PROFILE)
    parser.add_argument('--receipt', type=Path, help='New producer receipt; default is reviewed legacy package')
    parser.add_argument('--blob', type=Path, help='Required with --receipt; verify the generated bytes before binding')
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--check', action='store_true', help='Compare generated bytes, never write')
    args = parser.parse_args()
    profile = load_profile(args.profile)
    receipt = ar.load_json(args.receipt) if args.receipt else profile['default_package']
    if args.receipt:
        if not args.blob:
            parser.error('--receipt requires --blob')
        package_binding(receipt, profile)
        if args.blob.stat().st_size != receipt['blob_bytes'] or ar.digest(args.blob.read_bytes()) != receipt['blob_sha256']:
            raise ValueError('resource blob size/digest differs from producer receipt')
    elif args.blob:
        parser.error('--blob is only used with --receipt')
    data = manifest_header(receipt, profile).encode()
    if args.check:
        if args.output.read_bytes() != data:
            raise SystemExit('resource manifest differs from profile/receipt')
    else:
        with args.output.open('xb') as stream:
            stream.write(data)


if __name__ == '__main__':
    main()



