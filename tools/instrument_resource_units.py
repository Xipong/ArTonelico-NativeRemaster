#!/usr/bin/env python3
"""Bind logical resource loading in fresh retail AOT output.

No runtime dispatch observer and no host allocator. Enter the original loader
frame, invoke real AOT allocator unit_0000 entry69 (0x100388), then resume at
original 0x10243c. Pending frame survives normal depth/budget unwinds. Native
completion explicitly skips read/decode into the original restoring epilogue.
The mounted archive owns ordinary logical loads. The general LZR token loops are
replaced by their native owner, including serialized partial-run resumes.
Parent owns build/export.
"""
from __future__ import annotations
import argparse
import json
from pathlib import Path
import re
import shutil
import build_native_resources as resources
import resource_profile as profiles
import instrument_display_units as display_source
import instrument_hip_texture_units as hip_textures
import instrument_pointer_units as pointer_source
import instrument_room_objects as room_objects
import instrument_room_geometry as room_geometry
import instrument_room_tick as room_tick
import instrument_event_waits as event_waits
import instrument_field_rooms as field_rooms
import instrument_battle_targets as battle_targets
import instrument_battle_initiative as battle_initiative
import instrument_battle_admission as battle_admission
import instrument_battle_effect_identity as battle_effect_identity
import instrument_field_movement as field_movement
from instrument_fastboot_units import plain_path, read_inputs, load_binding, sha

PROFILE = profiles.load_profile()
LOADER = PROFILE['loader']
OWNER = LOADER['owner']
RECEIPT = 'at1-resource-instrumentation.json'
LOADER_SHA256 = LOADER['loader_sha256']
ALLOCATOR_SHA256 = LOADER['allocator_sha256']
WORDS = dict(LOADER['instruction_words'])
LZR_DECODER_SHA256 = '0bb25edfa165f4460827b99883391244bf94a394a6e8f79e9c326615ed4ef100'
STRINGS_OWNER = 'unit_00B5.cpp'
STRLEN_AOT_SHA256 = '5ef2cf891b5f28b518012fd8e29562a154100ebc755ab287a6a22f5a0bbca138'
STRLEN_ELF_SHA256 = '5caecea699c285ad369bb815bbfcaf3aab9fbc7fccd436b8c3fcaad270a7e97f'
MEMSET_AOT_SHA256 = 'fd495876d2245a52552e073e941fdec700b585dcc605bcbaa265af979385081a'
MEMSET_ELF_SHA256 = '09c7829fb0e061976495f53e07fa77cde5f74607c3657deb18319097cf4a51be'
STRLEN_CONTINUATIONS = {
    0x3d7064: (254, 'Entry'), 0x3d70dc: (255, 'Vector'),
    0x3d7158: (256, 'Word'), 0x3d7178: (257, 'Byte'),
}
LZR_WRAPPER_SHA256 = 'e602bbd1f1cda6c876d43c5353eb82c106ce127cf76623ad4ee7dc49fc612ea5'
LZR_CONTINUATIONS = {
    0x1037f0: 'Token', 0x1038c8: 'LiteralRun', 0x103900: 'FillRun',
    0x103904: 'FillStored', 0x10394c: 'ReferenceRun',
}
MEMSET_CONTINUATIONS = {
    0x3d5b7c: (158, 'Entry'), 0x3d5bb8: (159, 'Vectors'),
    0x3d5bdc: (160, 'WordStored'), 0x3d5c18: (161, 'Bytes'),
}


def instrument_strlen(text):
    if 'at1_native_strings::' in text:
        raise ValueError('duplicate native strlen instrumentation')
    original = block(text, 0x3d7064, 0x3d71a0)
    if sha(original.encode()) != STRLEN_AOT_SHA256:
        raise ValueError('native strlen complete body drift')
    owned = ''.join(f'L_{pc:08X}:\n'
                    '    ps2::at1_native_strings::length(c, '
                    f'ps2::at1_native_strings::Continuation::{name});\n'
                    '    return;\n'
                    for pc, (_, name) in STRLEN_CONTINUATIONS.items())
    return text.replace(original, owned, 1)


def instrument_memset(text):
    if 'at1_native_memory::' in text:
        raise ValueError('duplicate native memset instrumentation')
    original = block(text, 0x3d5b7c, 0x3d5c40)
    if sha(original.encode()) != MEMSET_AOT_SHA256:
        raise ValueError('native memset complete body drift')
    owned = ''.join(f'L_{pc:08X}:\n'
                    '    ps2::at1_native_memory::fill(c, '
                    f'ps2::at1_native_memory::Continuation::{name});\n'
                    '    return;\n'
                    for pc, (_, name) in MEMSET_CONTINUATIONS.items())
    return text.replace(original, owned, 1)


from instrument_scene_units import (
    QMAP_OWNER, QMAP_SPANS, instrument_qmap_atlas, QMAP_FIELD_BASIS, instrument_qmap_field_basis,
    validate_qmap_field_projection,
    WORLD_FREE_OWNER, WORLD_FREE_SPAN, instrument_world_free,
    FIELD_CAMERA_OWNER, FIELD_CAMERA_SPANS, FIELD_CAMERA_HOOKS, LOOK_AT_CAMERA_OWNER,
    instrument_field_camera, instrument_look_at_camera, validate_field_camera,
    SCENE_OWNER, SCENE_QUERIES, ACTOR_DEBUG_OWNER, ACTOR_INDEX_CALLER, ACTOR_MEMBERSHIP_SPANS,
    FIELD_INTERACTION_SPANS, instrument_field_interaction, validate_field_interaction,
    CAPTURE_OWNER, CAPTURE_SPANS, SPRITE_SPANS, ACTOR_UPDATE_OWNER,
    block, sprite_block, instrument_sprite_capture, inverse_sprite_capture,
    instrument_scene_capture, inverse_scene_capture, instrument_actor_update,
    instrument_scene_registry, validate_actor_membership,
)


def instrument_rest_talk_completion(source):
    # The durable status/affection mutation is owned by 18ADB8. The rest
    # modal's sole reader of its local history (2EDDC4) tests "any selected".
    # Keep that bit in the existing frame. Its ten unused row IDs previously
    # overwrote the count on selection 11, then wrote into the caller.
    completion = block(source, 0x2edc10, 0x2edc34)
    consumer = block(source, 0x2eddc4, 0x2eddf4)
    if (sha(completion.encode()) != '4266a511f9e6f019e54dbecec031b8ba61f6d80b534bd8d337c6f0c606658d62'
            or sha(consumer.encode()) != 'c4b3563d2a2c1f235dfe6d4351c754200c4b9b06fa7cbc6f080e9bc2729145ba'):
        raise ValueError('retail rest Talk Matter history source drift')
    return source.replace(completion, 'L_002EDC10:\n    st16(c.r[16].w[0] + 8308u, 1);\n    c.budget -= 9;\n', 1)


# Wallet setter and both independent shop sale continuations in SLPS-25604.
LEAF_TRANSACTIONS = {
    'unit_006F.cpp': (0x2bfcfc, 0x2bfd50, 'c4111740cc06b2308974a5d5fe41744954d956e47a9521885e0cf822255f7ed5'),
    'unit_0077.cpp': (0x2dd2d0, 0x2dd310, '241fa7ce8037a2202b7218ad60e88b1612070a337af2062d14604ff3a77255d7'),
    'unit_0078.cpp': (0x2e35dc, 0x2e361c, '7b45d86228f6485e3dab72b3b4e9bbf449f14775f5e1af8c91ea85f54bf22cdf'),
}


def instrument_leaf_wallet(source, owner):
    start, end, expected = LEAF_TRANSACTIONS[owner]
    original = block(source, start, end)
    if sha(original.encode()) != expected:
        raise ValueError(f'retail Leaf transaction drift at {start:08X}')
    if start == 0x2bfcfc:
        # Preserve the stock notification, return value, and guest budget.
        # Only the old unchecked shop can produce a legitimate over-limit
        # starting value. Keep the original setter for ordinary balances.
        after_load = '    set32(c.r[15], ld32((c.r[28].w[0] - 17040u)));\n'
        legacy = """    if (c.r[15].sw[0] > ps2::at1_leaf_wallet::limit) {
        const auto balance = ps2::at1_leaf_wallet::after_delta(c.r[15].sw[0], c.r[4].sw[0]);
        if (balance > ps2::at1_leaf_wallet::limit) {
            st32(c.r[28].w[0] - 17040u, balance);
            c.budget -= 14;
            goto L_002BFD38;
        }
    }
"""
        fixed = original.replace(after_load, after_load + legacy)
    else:
        # The two shop UIs debit stock and inventory independently. Share
        # only the wallet arithmetic, without the general setter's sound.
        fixed = original.replace('set32(c.r[15], c.r[15].w[0] + c.r[14].w[0]);',
                                 'set32(c.r[15], ps2::at1_leaf_wallet::after_delta(c.r[14].sw[0], c.r[15].sw[0]));')
    return '#include "at1_leaf_wallet.hpp"\n' + source.replace(original, fixed, 1)


COLLISION_OWNER = 'unit_0027.cpp'
COLLISION_FUNCTIONS = (
    (0x19F818, 0x19F980, 352, 'point_height(c, true)',
     'cc6062b02d4d2c9a594b7408cd67a198d3c38130756fdadd3d5046d37ff32b88',
     'afad9ae135fb5f1ef441fd0ece89c738d8d795fba48ccf6e596ed5e350d588f0'),
    (0x19F980, 0x19FAC4, 356, 'point_height(c, false)',
     'ced535b3d7ba2f82a890bc79ca83f25e3b0dabf977e0b50e601e9af074bdb62a',
     'c29404e4e549b6870a54f29621601677776861d656ecbd80581e434ae95a04d0'),
    (0x19FAC4, 0x19FBA8, 361, 'obstacle(c)',
     '0581da9d8802178522e95bd70f01c6f3212051ebc4f218c335db0cc5363eb05d',
     '0cb488ec0566e4cfa15bc53602da3616aa13b0bde12ea7c377477a7068bdf7eb'),
)
COLLISION_LIFETIME = (
    (0x19E388, 0x19E3D8, 201, 'retire(c.r[4].w[0])',
     '84bc0fe70a1d332c4b3770db821082543ca6f8434b7550a855d4f3597d021532',
     'ec353b8f852b8628d122e9855323baac1fe0920cbb7e47250fda347994b94cda'),
    (0x19F360, 0x19F75C, 322, 'retire(c.r[4].w[0])',
     '474d172476ec74c652d60d56d510c62781b023947323abe149486e6f90ce1f9c',
     '2e4461e5fcec130f15ad59692ad5639ead9c571db78d687e18d74a9d8e2a37f1'),
)
COLLISION_IMPORT_COMPLETE = 'L_0019F730:\n'
FIELD_SUPPORT_OWNER = 'unit_0029.cpp'
FIELD_SUPPORT_FUNCTIONS = (
    (0x1A6668, 0x1A69A8, 98, 'support(c)',
     'a06791da3106b24b44c27d8c65a3fb80c8b6424dd6fb8b50d8f2cb33dfaf96b3',
     '01ed07f36106680e1f105065323b7f5af7931f2a0fca8f1547fe42a64100db8b'),
    (0x1A6F50, 0x1A720C, 128, None,
     'e087d6d535a64e57da4f22d7b78ac2780913ff5fe247ad940480a7d8ba04e6b2',
     '05ac7d9bd9d25976dffb14f070904217b76391fa31ed5bf78f14f9eef5450638'),
)


def replace_field_query(source, pc, end, call):
    original = block(source, pc, end)
    entry = f'L_{pc:08X}:'
    replacement = ''
    if call:
        replacement = f'{entry}\n    ps2::at1_field_collision_source::{call};\n    return;\n'
    # Keep retired dispatch labels as refusals for a stored mid-function PC.
    remainder = source.replace(original, '')
    for label in re.findall(r'^L_[0-9A-F]{8}:', original, re.MULTILINE):
        if call and label == entry:
            continue
        if f'goto {label[:-1]};' in remainder:
            replacement += label + '\n'
    return source.replace(original, replacement +
                          '    throw std::runtime_error("Retired field collision continuation");\n', 1)


def instrument_field_support(source, image):
    for pc, end, entry, _, aot_hash, elf_hash in FIELD_SUPPORT_FUNCTIONS:
        if (sha(block(source, pc, end).encode()) != aot_hash or sha(image.read(pc, end - pc)) != elf_hash or
                source.count(f'case {entry}u: goto L_{pc:08X};') != 1):
            raise ValueError(f'native field support source drift at {pc:08X}')
    # The initialized residual 0 selects table [0][0], which returns empty
    # (shape 21). The first accepted layer therefore terminates that cell.
    for pc, word in ((0x19AE34, 0x0C06999A), (0xA0BBEC, 0x1A7234), (0xA0BC40, 0x1A7518),
                     (0x1A7518, 0x03E00008), (0x1A751C, 0x24020015)):
        if image.u32(pc) != word:
            raise ValueError(f'native field support binding drift at {pc:08X}')
    for pc, end, _, call, _, _ in FIELD_SUPPORT_FUNCTIONS:
        source = replace_field_query(source, pc, end, call)
    return '#include "at1_field_collision_source.hpp"\n#include <stdexcept>\n' + source


def instrument_field_collision(source, image):
    if 'at1_field_collision_source' in source or source.count(COLLISION_IMPORT_COMPLETE) != 1:
        raise ValueError('field collision owner is missing or already instrumented')
    for pc, end, entry, _, aot_hash, elf_hash in COLLISION_FUNCTIONS + COLLISION_LIFETIME:
        original = block(source, pc, end)
        if (sha(original.encode()) != aot_hash or sha(image.read(pc, end - pc)) != elf_hash or
                source.count(f'case {entry}u: goto L_{pc:08X};') != 1):
            raise ValueError(f'native field collision source drift at {pc:08X}')
    for pc, word in ((0x19AC8C, 0x0C067E06), (0x19AD30, 0x0C067E60),
                     (0x19AFE4, 0x0C067EB1), (0x19B0B0, 0x0C067EB1)):
        if image.u32(pc) != word:
            raise ValueError(f'native field collision caller drift at {pc:08X}')

    for pc, end, _, call, _, _ in COLLISION_FUNCTIONS:
        source = replace_field_query(source, pc, end, call)

    for pc, _, _, call, _, _ in COLLISION_LIFETIME:
        label = f'L_{pc:08X}:\n'
        source = source.replace(label, label + f'    ps2::at1_field_collision_source::{call};\n', 1)
    source = source.replace(COLLISION_IMPORT_COMPLETE, COLLISION_IMPORT_COMPLETE +
        '    ps2::at1_field_collision_source::publish(c.r[17].w[0]);\n', 1)
    return '#include "at1_field_collision_source.hpp"\n#include <stdexcept>\n' + source


EVENT_VM_OWNER = 'unit_0025.cpp'
EVENT_VM_BODIES = (
    (0x194FD0, 0x195040, 165, 'substitute_variables',
     'af4051c3b23db9ac757189fdb6826fb87576d9f1a0898d1e7dbddcb0cf693321',
     'ea6db6992fca051d8eca0ed9998406c85f3a866e7421d34407e43ba4a684fa1f'),
    (0x195040, 0x195104, 167, 'link_labels',
     '95d2c74e94ba339b6b1c3037684de87cd5f2082090c9cf590cb3c052312b0c8d',
     'c53c9b9dd0013afb216ad485cf40c7ea83d9a26c0faa4f76994fbb9da517cb5a'),
)
EVENT_EXECUTION_BODIES = (
    (0x195104, 0x1952ec, 171, 'primary',
     '133c047ff35b738be6099b5301e9bf8981fce6a4c23f60527799207e03b4ecb0',
     '4b696712934bca44690acb3c7e7d3a0b92bb1d7f832ca36994c7d1bf865ca0e8'),
    (0x1953a4, 0x195440, 191, 'secondary',
     'cde2fb2063958d5c69ce89acaa7db6b08b80e4860c2b2d8e984b8fc1f4a15fec',
     'a7a719b7383d9e5c4c0fd6d0f419dba0baf59a58ba0ab4bf94c6d5850c8cd206'),
)
EVENT_EXECUTION_RESUME = (0x1951a0, 175)
EVENT_EXECUTION_TABLES = (
    (0xa0a32c, 259, 'ed2d06f1bdcc5c2d2d42c34ab1b7ac87b2431665507eacce2118f9ceab89ccc0'),
    (0xa09eb4, 196, '1772a943b1a9d51caae70465a0149b65e5b524c9fca3df13125ca1c4ec5bb091'),
    (0xa0a1c4, 90, 'ea702e6011c03f7e96452514580f2dec8f55367751e8b660e4601f219e786e8c'),
    (0xa09cac, 18, '2074838772d508139e4efa5455b6b1ea6ee5951b65f2f998c027298f440ba4c7'),
)
EVENT_VM_CALLERS = {
    0x195324: 0x0c0653f4,
    0x195b08: 0x0c065410,
    0x195ba0: 0x0c065410,
    0x19607c: 0x0c065753,
    0x196094: 0x0c065753,
    0x1960ac: 0x0c06575d,
    0x1960fc: 0x0c065410,
    0x196188: 0x0c0654bb,
    **dict.fromkeys((0x18c8a8, 0x18ca6c, 0x18cbc4, 0x18ccb0, 0x18d064, 0x195330), 0x0c065441),
    0x1961ac: 0x0c0654e9,
    0x194648: 0x0c062f74,  # Choice presentation.
    0x194ba4: 0x0c063044,  # Event wait service.
    0x1927b0: 0x0c06337c,  # Dialogue presentation.
    0x1914f4: 0x0c061746,  # Dynamic actor resolver.
}
EVENT_LOADER_BODIES = (
    (0x195D28, 0x195D74, '5d8a01301fbe3b9bb40a0d423bdf010546c1d1353faf8cb7847ac000dcbc2b1c',
     '4eada5b32a2c7fd1d567b55979f4208c352ce4d2f055a2068317b6505e6f69cc'),
    (0x195D74, 0x196014, '33923df81458280e0c4909e5697d2ba77eddfde2880595826fdb685b4949beed',
     '52cf8a72773055b4fc6bd1502a7f54477aaa62069fa55c36a4156efd4cc7def2'),
)


def validate_event_vm(files, image):
    source = files[EVENT_VM_OWNER].decode()
    for lo, hi, entry, _, source_sha, code_sha in EVENT_VM_BODIES + EVENT_EXECUTION_BODIES:
        if (sha(block(source, lo, hi).encode()) != source_sha or
                sha(image.read(lo, hi - lo)) != code_sha or
                source.count(f'case {entry}u: goto L_{lo:08X};') != 1):
            raise ValueError(f'native Event VM body or direct entry drift at {lo:08X}')
        label = f'L_{lo:08X}:\n'.encode()
        if sum(data.count(label) for name, data in files.items() if name.endswith('.cpp')) != 1:
            raise ValueError(f'duplicate or missing native Event VM label at {lo:08X}')
    for pc, word in EVENT_VM_CALLERS.items():
        if image.u32(pc) != word:
            raise ValueError(f'native Event VM caller drift at {pc:08X}')
    resume, entry = EVENT_EXECUTION_RESUME
    if source.count(f'case {entry}u: goto L_{resume:08X};') != 1:
        raise ValueError('native Event VM continuation drift')
    for pc, count, expected in EVENT_EXECUTION_TABLES:
        if sha(image.read(pc, count * 4)) != expected:
            raise ValueError(f'native Event VM dispatch table drift at {pc:08X}')
    if sha(image.read(0x18c110, 0x318)) != 'cb130194ef4ba5cff11e6ed091d7f37f2566db31cc76391bb487194afe6df5b9':
        raise ValueError('native Event VM wait-service drift')
    for lo, hi, source_sha, code_sha in EVENT_LOADER_BODIES:
        original = block(source, lo, hi)
        if lo == 0x195D74:
            label = 'L_00195D74:\n'
            observers = (pointer_source.call(lo).replace(pointer_source.SESSION, pointer_source.DESKTOP_SESSION),
                         pointer_source.call(lo),
                         '    if (ps2::at1_text::observe(c, 0x00195D74u)) return;\n')
            for observer in observers:
                original = original.replace(label + observer, label, 1)
        if (sha(original.encode()) != source_sha or
                sha(image.read(lo, hi - lo)) != code_sha):
            raise ValueError(f'native event loader source drift at {lo:08X}')
    if (image.u32(0x1952f8) != 0xffbf0010 or
            sha(image.read(0x73abb0, 456 * 4)) != 'a2adc2c395ff4bc1e3f2cad83a844e3814cceeb2132732f84434f09dd39675ab'):
        raise ValueError('native event context ABI or opcode table drift')


def replace_bound_span(text, unit, lo, hi, replacement, *public_entries):
    original = block(text, lo, hi)
    retired = set(re.findall(r'^(L_[0-9A-F]{8}):', original, re.M)) - {f'L_{pc:08X}' for pc in public_entries}
    text = text.replace(original, replacement, 1)
    retired_entries = set()

    def remove_case(match):
        if match[2] not in retired:
            return match[0]
        retired_entries.add(match[1])
        return ''

    text = re.sub(r'^    case (\d+)u: goto (L_[0-9A-F]{8});\n', remove_case, text, flags=re.M)
    if retired.intersection(re.findall(r'goto (L_[0-9A-F]{8});', text)):
        raise ValueError('native migration leaves a caller to a retired label')
    table = re.search(r'(const std::uint16_t entries_'+unit+r'\[4096\] = \{)(.*?)(\n\};)', text, re.S)
    if not table:
        raise ValueError('native owner dispatch table missing')
    values = re.findall(r'\b\d+\b', table[2])
    if len(values) != 4096 or not retired_entries.issubset(values):
        raise ValueError('native owner continuation table drift')
    updated = re.sub(r'\b\d+\b', lambda match: '0' if match[0] in retired_entries else match[0], table[2])
    return text[:table.start(2)] + updated + text[table.end(2):]


def instrument_event_vm(text):
    if 'at1_event_vm' in text:
        raise ValueError('duplicate native Event VM instrumentation')
    for pc, end, _, name, _, _ in EVENT_VM_BODIES:
        replacement = f'L_{pc:08X}:\n    ps2::at1_event_vm::{name}(c);\n    return;\n'
        text = replace_bound_span(text, '0025', pc, end, replacement, pc)
    for pc, end, _, name, _, _ in EVENT_EXECUTION_BODIES:
        continuations = (EVENT_EXECUTION_RESUME[0],) if name == 'primary' else ()
        replacement = ''.join(f'L_{entry:08X}:\n    ps2::at1_event_vm::run(c, 0x{entry:08X}u, depth);\n    return;\n'
                              for entry in (pc, *continuations))
        text = replace_bound_span(text, '0025', pc, end, replacement, pc, *continuations)
    return '#include "at1_event_vm.hpp"\n' + text


def instrument_hotaru_admission(text):
    # EVD 889 stages Misha even between her departure and return. The five
    # authored alternatives check only Shurelia's membership. The final event
    # predicate can tail-call the same party query as condition opcode 0x0f.
    body = block(text, 0x1963f4, 0x1963fc)
    if sha(body.encode()) != '2764c096b686a2021192f27848c24707cd80a174593edb4b08a6aa19cdae6c56':
        raise ValueError('retail final event predicate drift')
    label = 'L_001963F4:\n'
    gate = ('    if (c.r[4].w[0] == 889u) {\n'
            '        set32(c.r[4], 2u);\n'
            '        return unit_0021(c, 377u, depth);\n'
            '    }\n')
    return text.replace(body, body.replace(label, label + gate), 1)


def instrument_event_loader(text):
    text = replace_bound_span(text, '0025', 0x195D28, 0x195D74,
                              'L_00195D4C:\n    ps2::at1_event::size(c);\n    return;\n', 0x195D4C)
    original = block(text, 0x195D74, 0x196014)
    # Text and pointer ownership observe the dispatch entry and the successful
    # epilogue. Retain the frame binding used by those existing consumers.
    prologue = original[:original.index('    c.r[15].d[0] = c.r[4].d[0] + 0ull;\n')]
    native = (
        '    c.r[18].d[0] = c.r[5].d[0];\n'
        '    c.r[16].d[0] = c.r[6].d[0];\n'
        '    c.budget -= 11;\n'
        '    if (ps2::at1_event::load(c)) goto L_00196014;\n'
        '    set32(c.r[2], 0u);\n'
        '    goto L_at1_event_return;\n')
    text = replace_bound_span(text, '0025', 0x195D74, 0x196014, prologue + native, 0x195D74)
    tail_start = text.index('L_00196014:\n')
    tail = text[tail_start:]
    success = '    set32(c.r[2], 0u + 1u);\n'
    observer = '    if (ps2::at1_text::observe(c, 0x00196014u)) return;\n'
    if not tail.removeprefix('L_00196014:\n').removeprefix(observer).startswith(success):
        raise ValueError('native event loader epilogue drift')
    return '#include "at1_event_script.hpp"\n' + text[:tail_start] + tail.replace(
        success, success + 'L_at1_event_return:\n', 1)


ARCHIVE_SPANS = (
    (0x102684, 0x102748, '993939d33fee427569b052dfa6c38b3b018c0a61d973271f0c4d2328b7c10448',
     '52e3f53f6e33ee181540e84a8576fd8b9872e80bb29d4a97448b12dbaa7020da'),
    (0x102610, 0x102684, '9fa65b4c747ffac396d080a293c711054dcaff661dd6f6bac5b8d5b402e5c2b4',
     '1eef4ef65d4d913a787284fbd0558746442d1e55b1da1c2340a4c48024c9e536'),
    (0x1027C8, 0x1028B8, '6d0a5141d793dc44fa647daaff9e2c4f4ef19c28d4b5f98c5ba6b4e07ae54270',
     'ee4f04cd0d3d2ea5071362c2d4c01f2ec5329b9fe88abb9d87f7e9152e93a266'),
    (0x1028B8, 0x102944, '0769ba2b104fde25e8658c6d5786ec21f2f2898b94d4bb5d2a6861aa73cd0cf8',
     '1590aad1093fe5e25282acf59b385cfafb9018b1caf50162006fdf1ecaf4492c'),
    (0x102944, 0x102978, 'aa0d3f0537feaf206f02e3c02df4f16204e4c00849b929904ae826b42fed0fc9',
     '35328446e6aca19296e813b321da5ebb932f1c4214f320f0e4202e4b99a238d7'),
    (0x102978, 0x1029F0, '99f9f04564cf0b0f981d88c518c3e52a925070b7b8c1380313ae2e4979893877',
     'ff80a7d2c0dc5451bedab7d9cc11f569ae78abd44800ee8527f8926a629b6f42'),
    (0x1029F0, 0x102A1C, '3450ad41b18ebaf3fcda83138e21770b037df43c4fec1e30408f509f77e030dc',
     '4fd85fa2899ee7716545fc0acdc5c52ed7afacb020c648607e558c094a3e254e'),
    (0x102A1C, 0x102C0C, '8afbb813236a884d28a1f63aa0fc351dfd7fad42cdb15262e3dfdae68bd539b8',
     '8142e4012a890af15107243d185c96430d8495ea2512090b6d4571830dca202f'),
    (0x102C0C, 0x102EF8, 'ce86ffee2dd78209620e3f93e5948e52e10926d63b17dabd2ff35ddb3a0f218c',
     'b44e8493adc40d2a670fa7454ba3193fc66060d20f2e37902e5f046e51e64a62'),
    (0x10301C, 0x103774, '793db9ae9400e1f21eec518f07e432f42e188677882ba9015d07b6041961afb6',
     'c64e267620d05740e7e4e688eb3c58ab1ebe218c34166e491f610521f45c6926'),
)


def validate_archive(text, image):
    for lo, hi, source_sha, code_sha in ARCHIVE_SPANS:
        if sha(block(text, lo, hi).encode()) != source_sha or sha(image.read(lo, hi-lo)) != code_sha:
            raise ValueError(f'native archive source drift at {lo:08X}')
    for pc, word in ((0x102584, 0x0c040a87), (0x102a68, 0x0c0413ed),
                     (0x106aa0, 0x0c040a2e), (0x2b8a80, 0x0c040a2e), (0x2cec04, 0x0c040a2e),
                     (0x105048, 0x0c040a7c), (0x105ae0, 0x0c040a7c),
                     (0x10cac8, 0x0c0408a6), (0x10cacc, 0x03a0282d),
                     # CRI file handle initialization and the transfer-limit argument.
                     (0x39c698, 0x24020200), (0x39c6bc, 0xae02002c), (0x39ce5c, 0x8e05002c)):
        if image.u32(pc) != word:
            raise ValueError(f'native archive caller drift at {pc:08X}')


def instrument_shurelia_school(text, image):
    # Node 162 owns the only 1220-DP offer for EVD 822. Its Hama branch
    # already names 162; the Don Leon branch names the level-four school.
    # Resolve the original operand at the read so old RAM checkpoints work too.
    group = image.u32(0x74ca50 + 28 * 822 + 12)
    if (group != 0x74a6b0 or image.u32(group + 16) != 0x7fffff44 or
            image.u32(group + 20) != 156 or image.u32(0x7182fc) != 822):
        raise ValueError('Shurelia school event binding drift')
    original = block(text, 0x196e6c, 0x196e70)
    load = '    set32(c.r[15], ld32((c.r[15].w[0] + 4u)));'
    if original.count(load) != 1 or image.u32(0x196e6c) != 0x8def0004:
        raise ValueError('event condition operand read drift')
    corrected = ('    { const auto operand = c.r[15].w[0] + 4u;\n'
                 '      const auto value = ld32(operand);\n'
                 f'      set32(c.r[15], operand == 0x{group + 20:x}u && value == 156u ? 162u : value); }}')
    text = text.replace(original, original.replace(load, corrected), 1)

    # Both unsuccessful EVD 823 endings clear their own completion byte with
    # opcode 0x44. The retail event-start stamp survives that command and is
    # part of the EventList save section. It distinguishes a retry from a first visit.
    absent = block(text, 0x1964c0, 0x1964e4)
    read = 'static_cast<std::int8_t>(ld8((c.r[14].w[0])))'
    if absent.count(read) != 1 or image.u32(0x1964e0) != 0x81cf0000:
        raise ValueError('event absence predicate drift')
    retry = """[&] {
        constexpr unsigned history = 0xd05fc8;
        const auto address = c.r[14].w[0];
        const auto event = c.r[10].w[0];
        const auto completed = static_cast<std::int8_t>(ld8(address));
        if (completed && address == history + 8 * 822 && event >= 818 && event <= 821 &&
            ld32(history + 8 * 823 + 4) != 0xffffffffu)
            return static_cast<std::int8_t>(ld8(history + 8 * 823));
        return completed;
    }()"""
    return text.replace(absent, absent.replace(read, retry), 1)


def packed_index(image):
    # The first occurrence of a name wins in the retail directory, including
    # members repeated in different FP packs. Keep only its ABI addresses.
    members = {}
    for pack in range(671):
        descriptor = 0x409da8 + 12 * pack
        table, count = image.u32(descriptor + 4), image.u32(descriptor + 8)
        for ordinal in range(count):
            row = table + 12 * ordinal
            name = image.u32(row)
            key = image.cstring(name, 64)[:-1]
            if key.endswith(b'.gz'):
                raise ValueError('unexpected gzip member in the bound retail FP directory')
            members.setdefault(key, (name, row, pack))
    for index in range(2805):
        if image.cstring(image.u32(0x3e6d88 + 12 * index), 64)[:-1].endswith(b'.gz'):
            raise ValueError('unexpected gzip member in the bound retail root directory')
    rows = ''.join(f'    {{0x{name:X}, 0x{row:X}, {pack}}},\n'
                   for _, (name, row, pack) in sorted(members.items()))
    return ('#pragma once\n#include "at1_archive_io.hpp"\n'
            'namespace ps2::at1_archive_io {\ninline constexpr PackedMember packed_members[] = {\n'
            + rows + '};\n}\n').encode()


def instrument_packed_lookup(text):
    owner = 'ps2::at1_archive_io'
    # Old serialized searches may be suspended before or after strcmp. The
    # saved frame contains both original arguments, so the pure query can restart.
    complete = block(text, 0x10271c, 0x102748)
    body = f"""L_00102684:
    {owner}::lookup_packed(c, {owner}::packed_members, c.r[4].w[0], c.r[5].w[0]);
    c.budget -= 14;
    c.pc = c.r[31].w[0];
    return;
L_001026C8:
L_001026DC:
L_001026E8:
    {owner}::lookup_packed(c, {owner}::packed_members, c.r[20].w[0], c.r[23].w[0]);
""" + complete
    return '#include "at1_pack_members.hpp"\n' + replace_bound_span(
        text, '0000', 0x102684, 0x102748, body, 0x102684, 0x1026c8, 0x1026dc, 0x1026e8)


def instrument_archive(text):
    owner = 'ps2::at1_archive_io'
    text = replace_bound_span(text, '0000', 0x102610, 0x102684,
                             f'L_00102610:\n    {owner}::lookup(c);\n    return;\n', 0x102610)
    # Keep the actual 0x104FB4 allocation and only ask the guest cache index
    # for its row when the cache reported a miss requiring publication.
    transfer = f'''L_00102A70:
    c.r[19].d[0] = c.r[2].d[0];
    if (!c.r[19].w[0]) goto L_00102BD0;
    c.r[14].d[0] = c.r[19].d[0];
    if (!ld32(c.r[29].w[0] + 48u)) goto L_00102BE4;
    c.r[4].d[0] = c.r[20].d[0];
    c.budget -= 2;
    {{ c.r[31].sd[0] = 0x00102A88u; if (depth < kMaxDepth) unit_0001(c, 135u, depth + 1u); else {{ c.pc = 0x001054D0u; return; }} if (c.pc != 0x00102A88u) [[unlikely]] return; }}
L_00102A88:
    {owner}::transfer(c);
    goto L_00102BE4;
'''
    text = replace_bound_span(text, '0000', 0x102A70, 0x102BD0, transfer, 0x102A70, 0x102A88)

    # The other raw-RPK readers and disk-copy routines form two isolated
    # subgraphs in SLPS-25604: no outside calls, stored entry points or
    # address-taking instructions. Keep the intervening live size queries.
    for lo, hi in ((0x102C0C, 0x102EF8), (0x10301C, 0x103774)):
        text = replace_bound_span(text, '0000', lo, hi, '')

    # Existing queue policy and the other DVD/FILEIO users retain their own
    # busy state. A named job is observed at the same pump or wait boundaries.
    def insert(pc, code):
        nonlocal text
        label = f'L_{pc:08X}:\n'
        if text.count(label) != 1:
            raise ValueError(f'native archive completion label drift at {pc:08X}')
        text = text.replace(label, label + code, 1)

    insert(0x1028D0, f'    if ({owner}::poll()) {{ set32(c.r[2], 1u); goto L_00102930; }}\n')
    insert(0x102944, f'    {owner}::wait();\n')
    insert(0x1029F0, f'    {owner}::wait();\n')
    insert(0x102978, f'    {owner}::wait();\n')
    insert(0x1029BC, f'    {owner}::wait();\n')
    src = block(text, 0x1027C8, 0x1028B8)
    busy = r'set32\(c.r\[15\], ld32\(\(c.r\[\d+\].w\[0\] - 17124u\)\)\);'
    dst, count = re.subn(busy, f'set32(c.r[15], {owner}::busy() ? 1u : ld32(0x40bd1cu));', src)
    if count != 2:
        raise ValueError('native archive queue admission drift')
    text = text.replace(src, dst, 1)
    return '#include "at1_archive_io.hpp"\n' + text


FADE_OWNER = 'unit_000C.cpp'


def instrument_scene_fade(source, image=None):
    lo, hi = 0x130fd4, 0x1311e0
    if (sha(block(source, lo, hi).encode()) != '2854d1b68601989cb0d1d44acec2c3c6cf0fad40d637c8df3aae00b5fd8ed3bd' or
            source.count('case 91u: goto L_00131158;') != 1 or
            (image is not None and sha(image.read(lo, hi-lo)) != '9fc53d8f75e6c88383eb1f35ef7616f85fe47c1f07b96ceceec0ac26e535f6b1')):
        raise ValueError('retail full-screen fade writer or flush continuation drift')
    if image is not None and image.read(0x58ddf0,16) != bytes.fromhex('018000000040233051f5ffffffffffff'):
        raise ValueError('retail full-screen fade source template drift')
    # Keep the source fade math and material setters. Resource owners already
    # publish into the ordered native scene; no scratch cursor or drain remains.
    start = source.index('    set32(c.r[15], ld32((c.r[16].w[0] + 48u)));',
                         source.index('L_00131110:'))
    tail = '    c.r[4].d[0] = c.r[16].d[0] + 0ull;\n    set32(c.r[5], 0u + 1u);'
    end = source.index(tail, source.index('L_00131180:'))
    replacement = (
        '    c.budget -= 23;\n'
        '    goto L_00131180;\n'
        'L_00131158:\nL_00131164:\n'
        '    throw std::runtime_error("Retired fade transport continuation");\n'
        'L_00131180:\n'
        '    ps2::screen_fade::publish(c);\n')
    return '#include "at1_scene_fade.hpp"\n' + source[:start] + replacement + source[end:]



def validate(files, elf):
    if profiles.load_profile()!=PROFILE:
        raise ValueError('resource profile changed; reload instrumenter')
    profiles.validate_manifest(Path(__file__).resolve().parents[1])
    data = resources.bound_elf(elf)
    image = profiles.validate_elf(data, PROFILE)
    for pc, word in WORDS.items():
        if image.u32(pc)!=word:
            raise ValueError('resource ELF instruction binding')
    if RECEIPT in files or any(any(marker in b for marker in (b'at1_native_resources', b'at1_native_lzr', b'at1_native_strings', b'at1_native_memory', b'at1_event_vm', b'at1_scene_registry', b'at1_scene_capture'))
                              for n,b in files.items() if n.endswith(('.cpp','.hpp'))):
        raise ValueError('already resource-instrumented')
    validate_event_vm(files, image)
    event_waits.validate(files, image)
    validate_archive(files[OWNER].decode(), image)
    instrument_field_collision(files[COLLISION_OWNER].decode(), image)
    instrument_field_support(files[FIELD_SUPPORT_OWNER].decode(), image)
    for unit in room_objects.SPANS:
        room_objects.instrument_unit(files[unit].decode(), unit, image)
    field_movement.validate(files, image)
    room_tick.validate(files, image)
    room_geometry.validate(files, image)
    display_source.validate(files, data)
    hip_textures.validate(files, data)
    text = files[OWNER].decode('utf-8')
    if (sha(block(text,LOADER['loader_start'],LOADER['loader_end']).encode())!=LOADER_SHA256 or
            sha(block(text,LOADER['allocator_start'],LOADER['allocator_end']).encode())!=ALLOCATOR_SHA256):
        raise ValueError('pinned original loader/allocator body drift')
    if (sha(block(text,0x1037bc,0x1039c4).encode()) != LZR_DECODER_SHA256 or
            sha(block(text,0x1039c4,0x103ac4).encode()) != LZR_WRAPPER_SHA256):
        raise ValueError('pinned original LZR decoder/wrapper body drift')
    instrument_scene_capture(files[CAPTURE_OWNER].decode('utf-8'))
    instrument_actor_update(files[ACTOR_UPDATE_OWNER].decode('utf-8'))
    instrument_scene_fade(files[FADE_OWNER].decode(), image)
    instrument_qmap_atlas(files[QMAP_OWNER].decode(), image)
    instrument_world_free(files[WORLD_FREE_OWNER].decode(),image)
    validate_field_camera(files,image)
    validate_qmap_field_projection(files[SCENE_OWNER].decode(),image)
    instrument_qmap_field_basis(files[CAPTURE_OWNER].decode(),image)
    for owner in field_rooms.SPANS:
        field_rooms.verify(files[owner].decode(),owner,image)
    field_rooms.verify_stage_material(files['unit_0016.cpp'].decode(),image)
    field_rooms.verify_room_material(files,image)
    battle_targets.verify(files, image)
    battle_initiative.verify(files, image)
    battle_admission.verify(files, image)
    battle_effect_identity.verify(files, image)
    for owner, lo, hi, aot_hash, elf_hash in CAPTURE_SPANS:
        if sha(block(files[owner].decode(),lo,hi).encode())!=aot_hash or sha(image.read(lo,hi-lo))!=elf_hash:
            raise ValueError('scene capture complete source/ELF drift')
    for owner,lo,hi,aot_hash,elf_hash in SPRITE_SPANS:
        instrument_sprite_capture(files[owner].decode(),owner)
        if sha(image.read(lo,hi-lo))!=elf_hash:raise ValueError('sprite complete ELF drift')
    validate_actor_membership(files, image)
    validate_field_interaction(files, image)
    for pc, (end, _, _, _, elf_hash) in SCENE_QUERIES.items():
        if sha(image.read(pc, end-pc)) != elf_hash:
            raise ValueError('native scene registry ELF body drift')
        label = f'L_{pc:08X}:\n'.encode()
        if sum(data.count(label) for name, data in files.items() if name.endswith('.cpp')) != 1:
            raise ValueError('duplicate native scene registry label')
    # Dialogue actor-position and script secondary-key consumers remain real JALs.
    for caller, word in ((0x13e610, 0x0c06bc41), (0x13f048, 0x0c06bc41), (0x1935a0, 0x0c06bc53)):
        if image.u32(caller) != word:
            raise ValueError('native scene registry caller drift')
    strings = files[STRINGS_OWNER].decode('utf-8')
    if (sha(block(strings,0x3d7064,0x3d71a0).encode()) != STRLEN_AOT_SHA256 or
            sha(image.read(0x3d7064,0x13c)) != STRLEN_ELF_SHA256):
        raise ValueError('pinned original strlen body drift')
    # Actual resource/path consumers, not an unused library wrapper.
    for caller in (0x101bb4,0x103134,0x103148):
        if image.u32(caller) != 0x0c0f5c19:
            raise ValueError('strlen caller binding drift')
    if (sha(block(strings,0x3d5b7c,0x3d5c40).encode()) != MEMSET_AOT_SHA256 or
            sha(image.read(0x3d5b7c,0xc0)) != MEMSET_ELF_SHA256):
        raise ValueError('pinned original memset body drift')
    for caller in (0x13385c,0x133c30,0x13aba0):
        if image.u32(caller) != 0x0c0f56df:
            raise ValueError('memset UI caller binding drift')
    for pc, (entry, _) in MEMSET_CONTINUATIONS.items():
        if strings.count(f'case {entry}u: goto L_{pc:08X};') != 1:
            raise ValueError('memset direct-entry mapping drift')
        label = f'L_{pc:08X}:\n'.encode()
        if sum(data.count(label) for name, data in files.items() if name.endswith('.cpp')) != 1:
            raise ValueError('duplicate memset continuation across units')
    for pc, (entry, _) in STRLEN_CONTINUATIONS.items():
        if strings.count(f'case {entry}u: goto L_{pc:08X};') != 1:
            raise ValueError('strlen direct-entry mapping drift')
        label=f'L_{pc:08X}:\n'.encode()
        if sum(data.count(label) for name,data in files.items() if name.endswith('.cpp')) != 1:
            raise ValueError('duplicate strlen label across units')
    for pc, entry in ((LOADER['loader_start'],LOADER['loader_entry']),
                      (LOADER['allocator_start'],LOADER['allocator_entry']),
                      (LOADER['continuation'],LOADER['continuation_entry'])):
        # Actual entry numbers are part of the generated call/depth contract.
        if text.count(f'case {entry}u: goto L_{pc:08X};')!=1:
            raise ValueError('resource direct-entry mapping drift')
    for pc, entry in ((0x1037bc,516), (0x1037f0,517), (0x1038c8,518),
                      (0x103900,519), (0x103904,520), (0x10394c,521),
                      (0x103974,522), (0x1039c4,523), (0x103a4c,525), (0x103a80,526)):
        if text.count(f'case {entry}u: goto L_{pc:08X};') != 1:
            raise ValueError('LZR direct-entry mapping drift')
    for pc in (LOADER['loader_start'],LOADER['continuation'],LOADER['epilogue'],0x1037f0,0x1039ac):
        label=f'L_{pc:08X}:\n'
        if sum(b.count(label.encode()) for n,b in files.items() if n.endswith('.cpp'))!=1:
            raise ValueError('duplicate resource label across units')
    return dict(format='at1-resource-aot-input-v1',elf_sha256=resources.ELF_SHA256,
        files={n:sha(b) for n,b in files.items()},loader_sha256=LOADER_SHA256,
        allocator_sha256=ALLOCATOR_SHA256,
        lzr_decoder_sha256=LZR_DECODER_SHA256,lzr_wrapper_sha256=LZR_WRAPPER_SHA256,
        strlen_aot_sha256=STRLEN_AOT_SHA256,strlen_elf_sha256=STRLEN_ELF_SHA256,
        memset_aot_sha256=MEMSET_AOT_SHA256,memset_elf_sha256=MEMSET_ELF_SHA256,
        scene_capture={f'{v[1]:08X}': {'aot_sha256':v[3], 'elf_sha256':v[4]} for v in CAPTURE_SPANS+SPRITE_SPANS},
        world_free={'aot_sha256':WORLD_FREE_SPAN[2], 'elf_sha256':WORLD_FREE_SPAN[3]},
        qmap_field_basis={'aot_sha256':QMAP_FIELD_BASIS[2], 'elf_sha256':QMAP_FIELD_BASIS[3]},
        field_collision={f'{pc:08X}': {'aot_sha256':aot, 'elf_sha256':code}
                         for pc, _, _, _, aot, code in
                         COLLISION_FUNCTIONS + COLLISION_LIFETIME + FIELD_SUPPORT_FUNCTIONS},
        field_camera={f'{lo:08X}': {'aot_sha256':aot, 'elf_sha256':code}
                      for _,lo,_,aot,code in FIELD_CAMERA_SPANS},
        qmap_atlas={f'{lo:08X}': {'aot_sha256':aot, 'elf_sha256':code} for lo, _, _, aot, code in QMAP_SPANS},
        display_source={f'{lo:08X}': {'aot_sha256':aot, 'elf_sha256':code}
                        for _,lo,_,aot,code in display_source.SPANS},
        hip_textures={f'{lo:08X}': {'aot_sha256':aot, 'elf_sha256':code}
                      for _,lo,_,aot,code in hip_textures.SPANS},
        scene_registry={f'{lo:08X}': {'aot_sha256': aot, 'elf_sha256': elf}
                        for _, lo, _, aot, elf in (*ACTOR_MEMBERSHIP_SPANS, ACTOR_INDEX_CALLER)},
        field_interaction={f'{lo:08X}': {'aot_sha256': aot, 'elf_sha256': elf}
                           for _, lo, _, aot, elf in FIELD_INTERACTION_SPANS},
        event_vm={f'{lo:08X}': {'aot_sha256': aot, 'elf_sha256': code}
                  for lo, _, _, _, aot, code in EVENT_VM_BODIES + EVENT_EXECUTION_BODIES},
        archive={f'{lo:08X}': {'aot_sha256': aot, 'elf_sha256': code} for lo, _, aot, code in ARCHIVE_SPANS},
        resource_profile_sha256=sha(profiles.DEFAULT_PROFILE.read_bytes()))


def instrument_battle_result_roster(source, image):
    # The results owner collects the battle party first, then appends reserves
    # from the persistent formation. A scripted stand-in can be in both.
    lo, hi = 0x1e39d4, 0x1e3cbc
    original = block(source, lo, hi)
    if (sha(original.encode()) != '6371107fb5f3d1c632f20ecae45d615ce2b712d15ad9eb4accd213a3c1dde953' or
            sha(image.read(lo, hi - lo)) != 'b7e1d3ba4db2af520de634f84f949fbe74a758ab800369a647ec5ad60ee5e2d5'):
        raise ValueError('battle result roster source drift')
    reserve = block(original, 0x1e3c00, 0x1e3c30)
    append = '    set32(c.r[15], c.r[21].w[0] << 1);'
    membership = """    for (unsigned row = 0; row < c.r[21].w[0]; ++row) {
        const auto actor = ld16(c.r[19].w[0] + 1036u + 2u * row);
        if (actor == c.r[16].w[0]) {
            set32(c.r[17], c.r[17].w[0] + 1u);
            goto L_001E3C38;
        }
    }
"""
    return source.replace(reserve, reserve.replace(append, membership + append))


RESOURCE_HOOKS = {f"{LOADER['loader_start']:08X}":'select the installed logical resource or active package before the real allocation',
    f"{LOADER['continuation']:08X}":'actual guest allocator completion -> original epilogue '+f"{LOADER['epilogue']:08X}",
    '001963F4':'require the staged Misha in the party for the Hotaru lost-Shurelia scene',
    '002EDC10': 'remember whether a Talk Matter was selected without indexing beyond the rest frame',
    **{f'{pc:08X}': 'settle Leaf against the retail wallet limit' for pc, _, _ in LEAF_TRANSACTIONS.values()},
    '00195D4C':'named PC event file size for the original campaign allocator',
    '00195D74':'publish native dialogue, choices and commands from the installed EVD catalog',
    '00102610':'lookup installed archive members by name',
    '00102684':'resolve FP members by their first authored directory entry',
    '00102A70':'publish the native whole-member read into the admitted retail borrower',
    '001028D0':'observe named archive completion at the game update point',
    '00102944':'finish named archive jobs at the blocking game boundary',
    '001037F0':'native LZR token engine and serialized partial-run continuations; original diagnostic/epilogue retained',
    '00103A4C':'LZR allocation failure returns without writing output',
    '0033EF60':'source-owned color/depth surfaces and explicit draw/present bank; complete display MMIO and GIF publisher retired',
    **{f'{lo:08X}':'native field actor membership, source callback ordering and registration lifetime'
       for _, lo, _, _, _ in ACTOR_MEMBERSHIP_SPANS},
    **{f'{pc:08X}':'first matching actor in native registration order' for pc in SCENE_QUERIES},
    '001C7934':'native NPC interaction search and action setup after original room-trigger priority',
    '001D3674':'record a new combatant for an automatically assigned effect row',
    '001D3700':'record a new combatant for a script-assigned effect row',
    '001E192C':'complete the admitted battle action for the same actor across roster replacement',
    '00213CE0':'keep the scheduled effect recipient across synchronous combatant replacement',
    '002161D4':'keep the summoner when selecting and issuing additional reinforcements',
    '001E3C00':'reserve reward eligibility excludes actors already awarded for battle participation',
    '001E1B5C':'native battle target lists, selection, committed effects and target plan lifetime',
    '001E7710':'native battle initiative, turn admission, forced actions and turn display state',
    '001E7A84':'observe the authored Reyvateil interrupt through native turn admission',
    '00128728':'source actor part completion and serialized submission advance',
    '00127ABC':'serialized source actor phase initialization before the original prologue',
    '00127CA4':'retained field HSE actor pose or ordered texture continuation before projection',
    '00127EE0':'ordered resident actor submission after original material callbacks',
    '00127EFC':'serialized actor submission continuation after material publication',
    '0015C000':'native Qmap sprite continuation owner; no projected scratch or packet geometry',
    **{pc:'persistent Qmap local geometry and GPU projection with original material continuations'
       for pc in ('0015C33C','0015CAD0','0015D184','0015D848')},
    '0015F730':'source Qmap scene traversal and preserved game callbacks',
    '001AFBA8':'publish field rooms at completion of authored loading',
    '001AFC28':'retire field rooms with their actual allocations',
    '001B03AC':'ordered field membership feeds the shared depth queue',
    '001B04CC':'group and subgroup events update native room activation',
    '001B0590':'spatial room appearance updates include inactive objects',
    '00160E74':'compiled offscreen field appearance and material state effects',
    '001DC27C':'retire previous stage environment before rebuilding its source',
    '001DCC88':'publish stage layers, visual floor and decor at completed import',
    '0019F730':'publish native collision field after authored base cells and room overlays are complete',
    '001964E0':'keep the missing guardian reachable after a recorded one-ring chapel failure',
    '00196E6C':'resolve the Don Leon school predicate at its level-five dive node',
    '001A6668':'native support under the actor footprint using the resolved collision field',
    '001A3B4C':'native field movement through ordered terrain, actor and room-object contacts',
    '001A6F50':'retire layer covering loop used only by the replaced support query',
    '001B2DA8':'select active room-object slots and build the native room volume index',
    '001B0B04':'retire active room membership and spatial coverage after gameplay teardown',
    '001AEDB8':'clear native active room membership at a field reset',
    '001B0DCC':'select work-bearing room slots and advance the ambient timer queue',
    '001BAE6C':'admit attached state, movement and specialized visual stages in authored order',
    '001B8F18':'construct native room geometry from the 52-byte authored record',
    '001C3710':'save room extents for the suspending one-object script operation',
    '001C4010':'save both room extents for the suspending two-object script operation',
    '001BAED8':'publish spatial coverage after movement commits both horizontal axes',
    '001BAC20':'publish both scripted door extents before the visual callbacks',
    '001BD878':'publish spatial coverage after a scripted room object translation',
    '001BCA88':'query actor clearance against native room geometry',
    '001BD1F8':'query obstruction against native room geometry',
    **{f'{pc:08X}':'query room-volume candidates in the authored interaction cell'
       for pc, _ in room_objects.INTERACTION_CELLS},
    **{f'{pc:08X}':'query spatial candidates before the authored room callback'
       for pc, *_ in room_objects.SCRIPT_VOLUME_QUERIES},
    **{f'{pc:08X}':'native field collision '+call for pc, _, _, call, _, _ in
       COLLISION_FUNCTIONS + COLLISION_LIFETIME},
    '003DBF5C':'retire native room and stage ownership at SDK allocation free before coalescing',
    **{f'{pc:08X}':'source-owned field camera publication/cut; original simulation and view stores retained'
       for pc,_,_ in FIELD_CAMERA_HOOKS},
    '00342308':'exact battle camera world pose publication after original look-at constructor',
    '001B248C':'opt-in source actor and camera observation begin',
    '001B24B0':'opt-in source actor and camera observation completion',
    **{f'{pc:08X}': 'native Event VM '+name for pc, _, _, name, _, _ in EVENT_VM_BODIES},
    **{f'{pc:08X}': 'native Event VM '+name + ' execution' for pc, _, _, name, _, _ in EVENT_EXECUTION_BODIES},
    **{f'{pc:08X}': 'native Event VM branch result or label resolution'
       for pc in (0x190434, 0x192488, 0x1925EC, 0x194650, 0x1946A4, 0x19475C,
                  0x194D44, 0x195B10, 0x195BB8, 0x196150)},
    '001951A0': 'resume the active native event after a game-service return or scheduler yield',
    '0018C110': 'retire guest EVD wait dispatch and move its latch into the event context',
    '0018B828': 'apply native event overlay phases at authored world update positions',
    '001988BC': 'retire guest mode polling with native author notifications',
    **{f'{pc:08X}':'native memset owner, including tails and serialized '+name+' continuation'
       for pc, (_, name) in MEMSET_CONTINUATIONS.items()},
    **{f'{pc:08X}':'complete native strlen, terminal scan and serialized '+name+' continuation'
       for pc, (_, name) in STRLEN_CONTINUATIONS.items()}}


def instrument_resource_loader(text):
    original = block(text, LOADER['loader_start'], LOADER['loader_end'])
    start = 'L_00102298:\n'
    frame = original.split(start, 1)[1].split('    c.r[4].d[0] = c.r[29].d[0] + 0ull;', 1)[0]
    # Retain the existing EE allocation, cache and decode return addresses. Names
    # are resolved once before entering any of those potentially yielding calls.
    body = start + '    {\n        const auto bytes = ps2::at1_native_resources::session().prepare(c);\n' + frame
    body += """        if (bytes) {
            set32(c.r[4], 16u);
            set32(c.r[5], bytes);
            c.budget -= 14;
            c.r[31].sd[0] = 0x0010243Cu;
            if (depth >= kMaxDepth) { c.pc = 0x00100388u; return; }
            unit_0000(c, 69u, depth + 1u);
            if (c.pc != 0x0010243Cu) return;
            goto L_0010243C;
        }
    }
"""
    # A snapshot can resume inside a completed name copy, append or lookup from
    # the previous loader. Its saved logical name and out-size are still live.
    probes = (0x1022c0, 0x1022d0, 0x1022dc, 0x102334, 0x10233c, 0x10234c,
              0x102358, 0x102398, 0x1023a4, 0x1023e4, 0x1023f0, 0x102400,
              0x102410, 0x102488, 0x102490, 0x1024a0)
    body += ''.join(f'L_{pc:08X}:\n' for pc in probes)
    body += """    {
        const auto source = ps2::at1_archive_io::resolve(ps2::at1_archive_io::packed_members, c.r[17].w[0]);
        set32(c.r[4], source.root_name);
        c.r[5].d[0] = c.r[18].d[0];
        set32(c.r[6], 0u);
        set32(c.r[16], source.member_row);
        const auto resume = source.member_row ? (source.compressed ? 0x00102388u : 0x001023D4u)
                                              : (source.compressed ? 0x001024B0u : 0x001024D8u);
        c.budget -= 10;
        c.r[31].sd[0] = resume;
        if (depth >= kMaxDepth) { c.pc = 0x0010257Cu; return; }
        unit_0000(c, 334u, depth + 1u);
        if (c.pc != resume) return;
        switch (resume) {
        case 0x00102388u: goto L_00102388;
        case 0x001023D4u: goto L_001023D4;
        case 0x001024B0u: goto L_001024B0;
        default: goto L_001024D8;
        }
    }
L_0010243C:
    if (!ps2::at1_native_resources::session().finish(c))
        throw std::runtime_error("missing native resource allocator continuation");
    goto L_001024D8;
"""
    body += block(text, 0x102388, 0x102398) + block(text, 0x1023d4, 0x1023e4)
    body += block(text, 0x1024b0, 0x1024f0)
    entries = [int(pc, 16) for pc in re.findall(r'^L_([0-9A-F]{8}):', body, re.M)]
    return replace_bound_span(text, '0000', 0x102298, 0x1024f0, body, *entries)


def instrument(folder, output, elf, binding=None, *, runtime=None):
    folder, output = plain_path(folder), plain_path(output)
    if output.exists() or output.is_relative_to(folder) or folder.is_relative_to(output):
        raise ValueError('fresh non-overlapping OWNED output required')
    files = read_inputs(folder)
    project=Path(__file__).resolve().parents[1]
    adapter_sources = profiles.adapter_sources(project, runtime)
    actual = validate(files,elf)
    if binding is not None and binding!=actual:
        raise ValueError('resource source snapshot drift')
    text=files[OWNER].decode('utf-8')
    allocator_unit = Path(OWNER).stem
    text = instrument_resource_loader(text)
    # The owned LZR wrapper must never hand a failed allocation to the decoder.
    # Return its existing null result through the original frame epilogue.
    lzr_allocated = 'L_00103A4C:\n'
    text = text.replace(lzr_allocated, lzr_allocated +
                        '    if (!c.r[2].w[0]) goto L_00103AAC;\n', 1)
    # Native owns all four token kinds and partial-run resumes. Retain the
    # serialized entry labels, original diagnostic call and completion frame;
    # none of the replaced instruction loops remains as a fallback.
    decoder_start = text.index('L_001037F0:\n')
    diagnostic = text.index('L_0010396C:\n', decoder_start)
    token_tail = text.index('L_0010397C:\n', diagnostic)
    complete = text.index('L_001039AC:\n', token_tail)
    native_lzr = ''
    for pc, continuation in LZR_CONTINUATIONS.items():
        native_lzr += (f'L_{pc:08X}:\n'
            '    {\n'
            '        const auto result = ps2::at1_native_lzr::decode(c, '
            f'ps2::at1_native_lzr::Continuation::{continuation});\n'
            '        if (result == ps2::at1_native_lzr::Result::Complete) goto L_001039AC;\n'
            '        if (result == ps2::at1_native_lzr::Result::Diagnostic) goto L_0010396C;\n'
            '        return;\n'
            '    }\n')
    text = text[:decoder_start] + native_lzr + text[diagnostic:token_tail] + text[complete:]
    transformed=dict(files)
    transformed['at1_pack_members.hpp'] = packed_index(profiles.validate_elf(resources.bound_elf(elf), PROFILE))
    text = instrument_packed_lookup(text)
    transformed[OWNER]=instrument_archive('#include "at1_native_resources.hpp"\n#include "at1_native_lzr.hpp"\n'+text).encode()
    strings=files[STRINGS_OWNER].decode('utf-8')
    strings=instrument_strlen(strings)
    strings=instrument_memset(strings)
    transformed[STRINGS_OWNER]=('#include "at1_native_strings.hpp"\n#include "at1_native_memory.hpp"\n'+strings).encode()
    transformed[FADE_OWNER]=instrument_scene_fade(files[FADE_OWNER].decode()).encode()
    transformed[CAPTURE_OWNER]=instrument_qmap_field_basis(
        instrument_scene_capture(files[CAPTURE_OWNER].decode())).encode()
    transformed[ACTOR_UPDATE_OWNER]=instrument_actor_update(transformed[ACTOR_UPDATE_OWNER].decode()).encode()
    for owner in field_rooms.SPANS:
        transformed[owner]=field_rooms.instrument(
            transformed[owner].decode(),owner,verify_text=False).encode()
    transformed[QMAP_OWNER]=instrument_qmap_atlas(files[QMAP_OWNER].decode()).encode()
    transformed[WORLD_FREE_OWNER]=instrument_world_free(files[WORLD_FREE_OWNER].decode()).encode()
    transformed[FIELD_CAMERA_OWNER]=instrument_field_camera(files[FIELD_CAMERA_OWNER].decode()).encode()
    transformed[LOOK_AT_CAMERA_OWNER]=instrument_look_at_camera(files[LOOK_AT_CAMERA_OWNER].decode()).encode()
    transformed[display_source.OWNER]=display_source.instrument_unit(
        files[display_source.OWNER].decode(),resources.bound_elf(elf)).encode()
    transformed[display_source.TEXTURE_OWNER]=display_source.instrument_texture_descriptors(
        transformed[display_source.TEXTURE_OWNER].decode()).encode()
    for owner in hip_textures.OWNERS:
        transformed[owner]=hip_textures.instrument_unit(transformed[owner].decode(),owner,resources.bound_elf(elf)).encode()
    for owner,*_ in SPRITE_SPANS:
        transformed[owner]=instrument_sprite_capture(files[owner].decode(),owner).encode()
    event_source = instrument_event_loader(transformed[EVENT_VM_OWNER].decode())
    event_source = instrument_hotaru_admission(event_source)
    transformed[EVENT_VM_OWNER] = instrument_event_vm(event_source).encode()
    collision_image = profiles.validate_elf(resources.bound_elf(elf), PROFILE)
    transformed[EVENT_VM_OWNER] = instrument_shurelia_school(
        transformed[EVENT_VM_OWNER].decode(), collision_image).encode()
    transformed[COLLISION_OWNER] = instrument_field_collision(
        transformed[COLLISION_OWNER].decode(), collision_image).encode()
    transformed[FIELD_SUPPORT_OWNER] = instrument_field_support(
        transformed[FIELD_SUPPORT_OWNER].decode(), collision_image).encode()
    for unit in room_objects.SPANS:
        transformed[unit] = room_objects.instrument_unit(transformed[unit].decode(), unit, collision_image).encode()
    # The room-object proof covers the debug range in unit 002A before the
    # distinct NPC author is replaced. Keep both substitutions on that unit.
    for owner in (SCENE_OWNER, ACTOR_DEBUG_OWNER):
        transformed[owner]=instrument_scene_registry(transformed[owner].decode(), owner).encode()
    owner = ACTOR_INDEX_CALLER[0]
    transformed[owner] = instrument_field_interaction(transformed[owner].decode()).encode()
    transformed['unit_007B.cpp'] = instrument_rest_talk_completion(transformed['unit_007B.cpp'].decode()).encode()
    for owner in LEAF_TRANSACTIONS:
        transformed[owner] = instrument_leaf_wallet(transformed[owner].decode(), owner).encode()
    movement_rules = field_movement.coverage_rules(collision_image)
    for unit in field_movement.SPANS:
        transformed[unit] = field_movement.instrument_unit(transformed[unit].decode(), unit, movement_rules).encode()
    for unit in room_tick.SPANS:
        transformed[unit] = room_tick.instrument_unit(transformed[unit].decode(), unit).encode()
    for unit in room_geometry.SPANS:
        transformed[unit] = room_geometry.instrument_unit(transformed[unit].decode(), unit).encode()
    for unit in battle_targets.SPANS:
        transformed[unit] = battle_targets.instrument(transformed[unit].decode(), unit).encode()
    for unit in battle_initiative.UNITS:
        transformed[unit] = battle_initiative.instrument(transformed[unit].decode(), unit).encode()
    for unit in battle_admission.SPANS:
        transformed[unit] = battle_admission.instrument(transformed[unit].decode(), unit).encode()
    for unit in battle_effect_identity.SPANS:
        transformed[unit] = battle_effect_identity.instrument(transformed[unit].decode(), unit).encode()
    battle_result_owner = 'unit_0038.cpp'
    transformed[battle_result_owner] = instrument_battle_result_roster(
        transformed[battle_result_owner].decode(), collision_image).encode()
    for unit in event_waits.SPANS:
        transformed[unit] = event_waits.instrument_unit(transformed[unit].decode(), unit).encode()
    receipt=dict(format='at1-resource-aot-output-v2',input=actual,
        instrumenter_sha256=sha(Path(__file__).read_bytes()),
        adapter_sources=adapter_sources,
        files={n:sha(b) for n,b in transformed.items()},
        hooks=RESOURCE_HOOKS,
        allocator={'pc':f"{LOADER['allocator_start']:08X}",'unit':allocator_unit,
                   'entry':LOADER['allocator_entry'],'continuation':f"{LOADER['continuation']:08X}"},
        scope='manifest-bound logical TIM2, complete native LZR token execution, source-owned display and HiP image resources, live actor geometry and scene queries, item effect state, event stream preparation and native strlen/memset loops; original CPU allocation, preemption checkpoints and raw .lzr ownership retained')
    if profiles.adapter_sources(project, runtime)!=adapter_sources:
        raise ValueError('resource manifest/source changed while binding')
    if files!=read_inputs(folder):
        raise ValueError('resource AOT input changed while binding')
    output.parent.mkdir(parents=True,exist_ok=True)
    output.mkdir()
    try:
        for name,data in transformed.items():
            with (output/name).open('xb') as f: f.write(data)
        with (output/RECEIPT).open('x',encoding='utf-8') as f:
            json.dump(receipt,f,indent=2); f.write('\n')
    except BaseException:
        shutil.rmtree(output)
        raise
    return receipt


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('operation',choices=('snapshot','apply'))
    for name in ('input','elf','output','binding','runtime'):
        p.add_argument('--'+name,type=Path,required=name in ('input','elf'))
    a=p.parse_args()
    if a.operation=='snapshot':
        if not a.binding: p.error('snapshot needs --binding')
        result=validate(read_inputs(a.input),a.elf)
        path=plain_path(a.binding)
        if path.is_relative_to(plain_path(a.input)): p.error('binding must be outside input')
        with path.open('x',encoding='utf-8') as f: json.dump(result,f,indent=2);f.write('\n')
    else:
        if not a.output: p.error('apply needs --output')
        result=instrument(a.input,a.output,a.elf,load_binding(a.binding) if a.binding else None, runtime=a.runtime)
    print(json.dumps({'format':result['format'],'files':len(result['files'])}))


if __name__=='__main__':
    main()



