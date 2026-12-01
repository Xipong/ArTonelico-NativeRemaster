#!/usr/bin/env python3
"""Add handled/fallthrough to the actual retail resource loader in fresh AOT output.

No runtime dispatch observer and no host allocator. Enter the original loader
frame, invoke real AOT allocator unit_0000 entry69 (0x100388), then resume at
original 0x10243c. Pending frame survives normal depth/budget unwinds. Native
completion explicitly skips read/decode into the original restoring epilogue.
Resource-package fallthrough remains intact. The general LZR token loops are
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
import instrument_hse_owner_units as hse_owner
import instrument_hse_dma_units as hse_dma
import instrument_model_resource_units as model_resource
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
    WORLD_FREE_OWNER, WORLD_FREE_SPAN, instrument_world_free,
    FIELD_CAMERA_OWNER, FIELD_CAMERA_SPANS, FIELD_CAMERA_HOOKS, LOOK_AT_CAMERA_OWNER,
    instrument_field_camera, instrument_look_at_camera, validate_field_camera,
    SCENE_OWNER, SCENE_QUERIES, CAPTURE_OWNER, CAPTURE_SPANS, SPRITE_SPANS,
    block, sprite_block, instrument_sprite_capture, inverse_sprite_capture,
    instrument_scene_capture, inverse_scene_capture,
    instrument_scene_registry, inverse_scene_registry,
)


ITEM_EFFECT_HOOKS = {
    'unit_0021.cpp': (0x184FF4, 116, 'apply_vital_delta(c, depth)'),
    'unit_0086.cpp': (0x31ABE0, 307, 'consume_inventory_delta(c)'),
    'unit_0089.cpp': (0x327DA0, 318, 'healing_range(c)'),
}
# The replaced endpoints, their inlined calls and the actual Items callers.
ITEM_EFFECT_BODIES = (
    ('unit_0021.cpp', 0x184FC4, 0x185120,
     'd09c371ca611d17d1dd1673d56d0ec978e236e4b8fb0a64e77dc357d6f7ff6fc',
     'b7d3d2e76a96819c35327ff6b69d788497c6af868bb74fbbbfac07d7b43d5d3b'),
    ('unit_0021.cpp', 0x18496C, 0x184A64,
     '55a093ed2754db35dcb42ab50501f9abb19f95a5777cb01da4a4a1c9f66599e4',
     '114c952dca39f5b4e9badb704916113be8a7e61ae12af02f31a9bd0a149f9533'),
    ('unit_0021.cpp', 0x184E40, 0x184E70,
     '73e03d75be58a033fcbca2abf885c90de4b603f1cc15e4d38653909f7687525d',
     '7228727ba535e62ea3326b7509cfb0437073ddf0531916d9b54384c9ab925b62'),
    ('unit_0021.cpp', 0x185CF0, 0x185D18,
     '764e5d1f4a677050ed508d2faf7a69a175831a05c7855fdce74e8d8ba49ebce1',
     '3395a364642996964da7e357e87a22c59fc429566062edc67ee98690aaf0bfe5'),
    ('unit_0086.cpp', 0x31ABA0, 0x31ACA0,
     '4285d7d6df7dab5d3887e1818ea37058879ee0b5c7d3c5996aefc75d77d0b5b6',
     'd05dcdec771fbc5a97dd510086697e98757063aaecd6bb0f7417e424f40bb44c'),
    ('unit_0089.cpp', 0x327D80, 0x327DFC,
     'bd95eb4175aee0767a585e1b5e7c73951b2de8349a03539e3554c1971d3bb0af',
     'edf1716a73e96b58f3c5960f4efee74bef56620946b41a70e6a48ae37e5d05fb'),
    ('unit_0089.cpp', 0x327DFC, 0x327F84,
     'edd67c3ccad6a099d29061d9f40e0b475ae299903df32ad53fa1d885565d5e78',
     'b722c3bee838ec8515677cc6527fc285b173deb35586c94a144a876d31fc1762'),
    ('unit_008A.cpp', 0x32818C, 0x328370,
     'ad596dfb016f0f204b5b982f8278f1cc234dde3b3fb221d593ede54740676f8e',
     'bf91f27e749dc5c2d9fbf61506d7d3bb7b665e1e40d29ce295e574bed26d6037'),
)


def validate_item_effects(files, image):
    for name, lo, hi, source_sha, code_sha in ITEM_EFFECT_BODIES:
        if (sha(block(files[name].decode(), lo, hi).encode()) != source_sha or
                sha(image.read(lo, hi - lo)) != code_sha):
            raise ValueError(f'native item effects body drift at {lo:08X}')
    for name, (pc, entry, _) in ITEM_EFFECT_HOOKS.items():
        label = f'L_{pc:08X}:\n'.encode()
        if sum(data.count(label) for name_, data in files.items() if name_.endswith('.cpp')) != 1:
            raise ValueError(f'duplicate or missing native item effects label in {name}')
        if files[name].count(f'case {entry}u: goto L_{pc:08X};'.encode()) != 1:
            raise ValueError(f'native item effects direct entry drift in {name}')


def instrument_item_effects(text, name):
    pc, _, call = ITEM_EFFECT_HOOKS[name]
    label = f'L_{pc:08X}:\n'
    if text.count(label) != 1 or 'at1_item_effects' in text:
        raise ValueError(f'native item effects transform drift in {name}')
    hook = f'    if (ps2::at1_item_effects::{call}) return;\n'
    return '#include "at1_item_effects.hpp"\n' + text.replace(label, label + hook, 1)


EVENT_VM_OWNER = 'unit_0025.cpp'
EVENT_VM_BODIES = (
    (0x194FD0, 0x195040, 165, 'substitute_variables',
     'af4051c3b23db9ac757189fdb6826fb87576d9f1a0898d1e7dbddcb0cf693321',
     'ea6db6992fca051d8eca0ed9998406c85f3a866e7421d34407e43ba4a684fa1f'),
    (0x195040, 0x195100, 167, 'link_labels',
     'e9ac87c902db1f96e0436fb4ed875e5436c1e28fbe832f8fed5e73b3c208ca9c',
     '3034d961e45d16cf4635a1c412776962a8a25f02f058fb33178ced9899640949'),
)
EVENT_VM_CALLERS = {
    0x195324: 0x0c0653f4,
    0x195b08: 0x0c065410,
    0x195ba0: 0x0c065410,
    0x1960fc: 0x0c065410,
}


def validate_event_vm(files, image):
    source = files[EVENT_VM_OWNER].decode()
    for lo, hi, entry, _, source_sha, code_sha in EVENT_VM_BODIES:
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


def instrument_event_vm(text):
    if 'at1_event_vm' in text:
        raise ValueError('duplicate native Event VM instrumentation')
    for pc, _, _, name, _, _ in EVENT_VM_BODIES:
        label = f'L_{pc:08X}:\n'
        if text.count(label) != 1:
            raise ValueError(f'native Event VM transform drift at {pc:08X}')
        text = text.replace(label, label + f'    if (ps2::at1_event_vm::{name}(c)) return;\n', 1)
    return '#include "at1_event_vm.hpp"\n' + text


FADE_OWNER = 'unit_000C.cpp'


def instrument_scene_fade(source, image=None):
    lo, hi = 0x130fd4, 0x1311e0
    if (sha(block(source, lo, hi).encode()) != '2854d1b68601989cb0d1d44acec2c3c6cf0fad40d637c8df3aae00b5fd8ed3bd' or
            source.count('case 91u: goto L_00131158;') != 1 or
            (image is not None and sha(image.read(lo, hi-lo)) != '9fc53d8f75e6c88383eb1f35ef7616f85fe47c1f07b96ceceec0ac26e535f6b1')):
        raise ValueError('retail full-screen fade writer or flush continuation drift')
    if image is not None and image.read(0x58ddf0,16) != bytes.fromhex('018000000040233051f5ffffffffffff'):
        raise ValueError('retail full-screen fade source template drift')
    # Attach provenance to the authored four QWs before the stock bank flush.
    tail = '    c.r[4].d[0] = c.r[16].d[0] + 0ull;\n    set32(c.r[5], 0u + 1u);'
    at = source.index(tail, source.index('L_00131180:'))
    hook = (
        '    if (ps2::gs::scene_fade::enabled()) {\n'
        '        const auto addr=c.r[15].w[0]-ps2::gs::scene_fade::bytes;\n'
        '        const auto sp=c.r[29].w[0];\n'
        '        const bool new_game=sp<=kRamSize-112 && ld64(sp+72)==0x13120c && ld64(sp+96)==0x2cdd40;\n'
        '        if (!new_game && addr>=kScratchpadBase && addr<=kScratchpadBase+kScratchpadSize-ps2::gs::scene_fade::bytes)\n'
        '            ps2::gs::scene_fade::authored(addr, {PS2_SPR+(addr-kScratchpadBase),ps2::gs::scene_fade::bytes});\n'
        '    }\n')
    return '#include "at1_scene_fade.hpp"\n' + source[:at] + hook + source[at:]


FIELD_PICKUP_LABEL = 'L_001BE81C:\n'
FIELD_PICKUP_CALL = '    if (ps2::at1_field_progression::defer_soleil_stone_pickup(c)) return;\n'


def field_pickup_owner(files, image):
    # Source chain: map row -> exact actor descriptor -> exact one-item payload.
    # Also bind the dispatch slot and the competing automatic and craft owners.
    words = {
        0x8422d4: 0x8229f8, 0x8229f8: 0x6409018d, 0x822a1c: 0x7fbef8,
        0x7fbef8: 0x00010054, 0xa10660: 0x1beb34,
        0x1be81c: 0x27bdfd50, 0x1bed90: 0x0c0c6ae8,
        0x1990dc: 0x0c065d2e, 0x199164: 0x0c06c637,
        0x74f51c: 0x742b28, 0x74f520: 0x742b40,
        0x74f53c: 0x742bb0, 0x742bb8: 0x7fffff01, 0x742bbc: 391,
    }
    owners = [name for name, data in files.items() if name.endswith('.cpp')
              and FIELD_PICKUP_LABEL.encode() in data]
    if (any(image.u32(pc) != word for pc, word in words.items()) or len(owners) != 1
            or files[owners[0]].count(FIELD_PICKUP_LABEL.encode()) != 1
            or sha(block(files[owners[0]].decode(), 0x1be81c, 0x1be850).encode())
            != '9f393e239baaccb547dd912c539928f32137ac7392afd9ceb370238e4417025e'):
        raise ValueError('retail field pickup/event ownership drift')
    return owners[0]


def instrument_field_pickup(data):
    return b'#include "at1_field_progression.hpp"\n' + data.replace(
        FIELD_PICKUP_LABEL.encode(), (FIELD_PICKUP_LABEL + FIELD_PICKUP_CALL).encode(), 1)


STORY_EVENT_LABEL = 'L_001970B8:\n'
INSTALL_CONDITION_LABEL = 'L_001963FC:\n'


def validate_story_event_order(files, image):
    # Immediate handoff (974): stock recipe 110/membership checks. Rest row
    # 59 already rechecks inventory after 973 and excludes completed 974.
    words = {
        0x1970b8: 0x27bdffc0, 0x1974ec: 0x24040005,
        0x3151f4: 0x0c065d38, 0x31523c: 0x0c0c6ae8,
        0x74c9e8: 0x7fffff02,
        0x74c9ec: 975, 0x74c9f0: 0x7fffff0f, 0x74c9f4: 2,
        0x74c9f8: 0x7fffff2a, 0x74c9fc: 110,
        0x3274a8: 0x860e0012, 0x327630: 0x0c062b13,
        0x2ed1f8: 0x85c60002,
        0x196f6c: 0x0c0658ff, 0x196f74: 0x8faf0000,
        0x196d38: 0x10000049, 0x196d3c: 0x240f0020,
        0x7532b0: 0x74c2f0, 0x7532e8: 0x74c480,
    }
    source = files[EVENT_VM_OWNER].decode()
    rest_row = bytes.fromhex('0200ffffcf030a000000cd03ce03ffffb9036e00ffff')
    if (any(image.u32(pc) != word for pc, word in words.items())
            or image.read(0x735ec2, len(rest_row)) != rest_row
            or source.count(STORY_EVENT_LABEL) != 1
            or any(sha(image.read(a, 4 * 0x38)) != digest for a, digest in (
                (0x74c2f0, 'f6b97f18d833454539ee819e67491679018c5948af52dc06486ee5dd90f42b79'),
                (0x74c480, '42eaca54d6c716d39104f444c528b7f2cbc5523d3b0378555f60627b1b64d80a')))
            or source.count(INSTALL_CONDITION_LABEL) != 1
            or sha(block(source, 0x1963fc, 0x196ef4).encode())
            != 'afb30a1d3336455ae7d09e81f26771d41716ce4d9adfa838844b67311dd5b822'
            or source.count('case 432u: goto L_001970B8;') != 1
            or sha(block(source, 0x1970b8, 0x1971bc).encode())
            != '47a077c86247bc4e4d445ac4b5f03cb0e5b70eb616c26fc95a0996705cbc27c6'):
        raise ValueError('retail story event order ownership drift')


def instrument_story_event_order(source):
    for label, fn in ((STORY_EVENT_LABEL, 'defer_story_event'),
                      (INSTALL_CONDITION_LABEL, 'allow_first_install_condition')):
        hook = f'    if (ps2::at1_field_progression::{fn}(c)) return;\n'
        source = source.replace(label, label + hook, 1)
    return '#include "at1_field_progression.hpp"\n' + source


TENBA_RETURN_OWNER = 'unit_0026.cpp'
TENBA_RETURN_LABEL = 'L_0019B548:\n'


def validate_tenba_return(files, image):
    # The original EVD 81 warp preserves its source cell. Bind the field
    # interpreter, the stock placement and the authored reverse doorway.
    spans = (
        ('unit_0024.cpp', 0x1934b0, 0x193578, '1e2c26e12d5a8f01cfed58727dcbb22ea6dc8e58a8904a2421fe4f32bde0247f'),
        (TENBA_RETURN_OWNER, 0x19b518, 0x19b5c8, 'b1b2788ab8d3f7d740f58debb0507227e5d626657e20fe6d16fc004b9087f8ba'),
    )
    if (image.u32(0xa0a32c + 4*0x92) != 0x1934b0 or image.u32(0x83ad44) != 0x80d610
            or image.u32(0x80d63c) != 0x7f46d0
            or image.read(0x7f46d0, 24) != bytes.fromhex('040100000000904100001842000000000400000000000000')
            or any(sha(block(files[name].decode(), lo, hi).encode()) != pin
                   for name, lo, hi, pin in spans)
            or files[TENBA_RETURN_OWNER].count(TENBA_RETURN_LABEL.encode()) != 1):
        raise ValueError('retail Tenba return placement ownership drift')


def instrument_tenba_return(data):
    marker = TENBA_RETURN_LABEL.encode()
    return b'#include "at1_field_progression.hpp"\n' + data.replace(
        marker, marker + b'    ps2::at1_field_progression::repair_tenba_return(c);\n', 1)


def validate(files, elf):
    if profiles.load_profile()!=PROFILE:
        raise ValueError('resource profile changed; reload instrumenter')
    profiles.validate_manifest(Path(__file__).resolve().parents[1])
    data = resources.bound_elf(elf)
    image = profiles.validate_elf(data, PROFILE)
    for pc, word in WORDS.items():
        if image.u32(pc)!=word:
            raise ValueError('resource ELF instruction binding')
    if RECEIPT in files or any(any(marker in b for marker in (b'at1_native_resources', b'at1_native_lzr', b'at1_native_strings', b'at1_native_memory', b'at1_item_effects', b'at1_event_vm', b'at1_field_progression', b'at1_scene_registry', b'at1_scene_capture', b'at1_hse_owner_hooks', b'at1_hse_dma_hooks', b'at1_model_resource_hooks'))
                              for n,b in files.items() if n.endswith(('.cpp','.hpp'))):
        raise ValueError('already resource-instrumented')
    validate_item_effects(files, image)
    validate_event_vm(files, image)
    validate_story_event_order(files, image)
    validate_tenba_return(files, image)
    field_pickup = field_pickup_owner(files, image)
    event_source = files['unit_0025.cpp'].decode()
    for lo, hi, digest in (
        (0x195d4c, 0x195d74, 'cf760ff391493e21319de72e48611a16a19386eea89f536dd68fc9eb5923c414'),
        (0x195da0, 0x196014, '01a61f35a09247d09fb5f1a4569a1b950f5d21cd4ef5ccb080c79d92f968b192'),
    ):
        if sha(block(event_source, lo, hi).encode()) != digest:
            raise ValueError('retail event loader source drift')
    text = files[OWNER].decode('utf-8')
    if (sha(block(text,LOADER['loader_start'],LOADER['loader_end']).encode())!=LOADER_SHA256 or
            sha(block(text,LOADER['allocator_start'],LOADER['allocator_end']).encode())!=ALLOCATOR_SHA256):
        raise ValueError('pinned original loader/allocator body drift')
    if (sha(block(text,0x1037bc,0x1039c4).encode()) != LZR_DECODER_SHA256 or
            sha(block(text,0x1039c4,0x103ac4).encode()) != LZR_WRAPPER_SHA256):
        raise ValueError('pinned original LZR decoder/wrapper body drift')
    instrument_scene_capture(files[CAPTURE_OWNER].decode('utf-8'))
    instrument_scene_fade(files[FADE_OWNER].decode(), image)
    instrument_qmap_atlas(files[QMAP_OWNER].decode(), image)
    instrument_world_free(files[WORLD_FREE_OWNER].decode(),image)
    validate_field_camera(files,image)
    instrument_qmap_field_basis(files[CAPTURE_OWNER].decode(),image)
    for owner, lo, hi, aot_hash, elf_hash in CAPTURE_SPANS:
        if sha(block(files[owner].decode(),lo,hi).encode())!=aot_hash or sha(image.read(lo,hi-lo))!=elf_hash:
            raise ValueError('scene capture complete source/ELF drift')
    for owner,lo,hi,aot_hash,elf_hash in SPRITE_SPANS:
        instrument_sprite_capture(files[owner].decode(),owner)
        if sha(image.read(lo,hi-lo))!=elf_hash:raise ValueError('sprite complete ELF drift')
    for owner,(lo,hi,_,elf_hash) in hse_owner.SPANS.items():
        hse_owner.instrument(files[owner].decode(),owner)
        if sha(image.read(lo,hi-lo))!=elf_hash:raise ValueError('HSE owner complete ELF drift')
        for pc in (lo,hi):
            if sum(data.count(f'L_{pc:08X}:\n'.encode()) for name,data in files.items() if name.endswith('.cpp'))!=1:
                raise ValueError('duplicate HSE owner source label')
    for owner in hse_dma.OWNERS:
        original=files[owner].decode()
        composed=hse_owner.instrument(original,owner) if owner in hse_owner.SPANS else original
        hse_dma.instrument(composed,owner)
    for owner,(lo,hi,_,elf_hash) in hse_dma.SPANS.items():
        if sha(image.read(lo,hi-lo))!=elf_hash:raise ValueError('HSE DMA complete ELF drift')
        for pc in (lo,hi):
            if sum(data.count(f'L_{pc:08X}:\n'.encode()) for name,data in files.items() if name.endswith('.cpp'))!=1:
                raise ValueError('duplicate HSE DMA source label')
    for owner, spans in model_resource.SPANS.items():
        model_resource.validate(files[owner].decode(), owner)
        for lo, hi, _, digest in spans:
            if sha(image.read(lo, hi-lo)) != digest:
                raise ValueError('model lifecycle complete ELF drift')
        for pc in model_resource.SITES[owner]:
            if sum(data.count(f'L_{pc:08X}:\n'.encode()) for name,data in files.items() if name.endswith('.cpp')) != 1:
                raise ValueError('duplicate model lifecycle label')
    scene = files[SCENE_OWNER].decode('utf-8')
    instrument_scene_registry(scene)  # Exact complete bodies and entry dispatch.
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
        field_pickup_owner=field_pickup,
        allocator_sha256=ALLOCATOR_SHA256,
        lzr_decoder_sha256=LZR_DECODER_SHA256,lzr_wrapper_sha256=LZR_WRAPPER_SHA256,
        strlen_aot_sha256=STRLEN_AOT_SHA256,strlen_elf_sha256=STRLEN_ELF_SHA256,
        memset_aot_sha256=MEMSET_AOT_SHA256,memset_elf_sha256=MEMSET_ELF_SHA256,
        scene_capture={f'{v[1]:08X}': {'aot_sha256':v[3], 'elf_sha256':v[4]} for v in CAPTURE_SPANS+SPRITE_SPANS},
        world_free={'aot_sha256':WORLD_FREE_SPAN[2], 'elf_sha256':WORLD_FREE_SPAN[3]},
        qmap_field_basis={'aot_sha256':QMAP_FIELD_BASIS[2], 'elf_sha256':QMAP_FIELD_BASIS[3]},
        field_camera={f'{lo:08X}': {'aot_sha256':aot, 'elf_sha256':code}
                      for _,lo,_,aot,code in FIELD_CAMERA_SPANS},
        qmap_atlas={f'{lo:08X}': {'aot_sha256':aot, 'elf_sha256':code} for lo, _, _, aot, code in QMAP_SPANS},
        hse_owner={f'{v[0]:08X}': {'aot_sha256':v[2], 'elf_sha256':v[3]} for v in hse_owner.SPANS.values()},
        hse_dma={f'{v[0]:08X}': {'aot_sha256':v[2], 'elf_sha256':v[3]} for v in hse_dma.SPANS.values()},
        scene_registry={f'{pc:08X}': {'aot_sha256': v[3], 'elf_sha256': v[4]} for pc, v in SCENE_QUERIES.items()},
        event_vm={f'{lo:08X}': {'aot_sha256': aot, 'elf_sha256': code}
                  for lo, _, _, _, aot, code in EVENT_VM_BODIES},
        item_effects={f'{lo:08X}': {'aot_sha256': aot, 'elf_sha256': code}
                      for _, lo, _, aot, code in ITEM_EFFECT_BODIES},
        resource_profile_sha256=sha(profiles.DEFAULT_PROFILE.read_bytes()))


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
    original=block(text,LOADER['loader_start'],LOADER['loader_end'])
    start=f"L_{LOADER['loader_start']:08X}:\n"
    continuation=f"L_{LOADER['continuation']:08X}:\n"
    epilogue=f"L_{LOADER['epilogue']:08X}"
    allocator_unit=Path(OWNER).stem
    # Retain exact original callee-save frame stores/register moves.
    prologue=original.split(start,1)[1].split('    c.r[4].d[0] = c.r[29].d[0] + 0ull;\n',1)[0]
    # The full original bodies remain pinned; only profile-owned call targets
    # are emitted here. The allocator ABI and restored guest frame are unchanged.
    begin = (
        '    {\n'
        '        const auto native_size = ps2::at1_native_resources::session().prepare(c);\n'
        '        if (native_size) {\n' + prologue +
        '            set32(c.r[4], 16u);\n'
        '            set32(c.r[5], native_size);\n'
        '            c.budget -= 14;\n'
        f"            {{ c.r[31].sd[0] = static_cast<std::int32_t>(0x{LOADER['continuation']:08X}u); "
        f"if (depth < kMaxDepth) {allocator_unit}(c, {LOADER['allocator_entry']}u, depth + 1u); "
        f"else {{ c.pc = 0x{LOADER['allocator_start']:08X}u; return; }} "
        f"if (c.pc != 0x{LOADER['continuation']:08X}u) [[unlikely]] return; }}\n"
        f"            goto L_{LOADER['continuation']:08X};\n"
        '        }\n'
        '    }\n'
    )
    text=text.replace(start,start+begin,1)
    text=text.replace(continuation,continuation+'    if (ps2::at1_native_resources::session().finish(c)) { goto '+epilogue+'; }\n',1)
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
    transformed[OWNER]=('#include "at1_native_resources.hpp"\n#include "at1_native_lzr.hpp"\n'+text).encode()
    strings=files[STRINGS_OWNER].decode('utf-8')
    strings=instrument_strlen(strings)
    strings=instrument_memset(strings)
    transformed[STRINGS_OWNER]=('#include "at1_native_strings.hpp"\n#include "at1_native_memory.hpp"\n'+strings).encode()
    transformed[SCENE_OWNER]=instrument_scene_registry(files[SCENE_OWNER].decode()).encode()
    transformed[FADE_OWNER]=instrument_scene_fade(files[FADE_OWNER].decode()).encode()
    transformed[CAPTURE_OWNER]=instrument_qmap_field_basis(
        instrument_scene_capture(files[CAPTURE_OWNER].decode())).encode()
    transformed[QMAP_OWNER]=instrument_qmap_atlas(files[QMAP_OWNER].decode()).encode()
    transformed[WORLD_FREE_OWNER]=instrument_world_free(files[WORLD_FREE_OWNER].decode()).encode()
    transformed[FIELD_CAMERA_OWNER]=instrument_field_camera(files[FIELD_CAMERA_OWNER].decode()).encode()
    transformed[LOOK_AT_CAMERA_OWNER]=instrument_look_at_camera(files[LOOK_AT_CAMERA_OWNER].decode()).encode()
    for owner,*_ in SPRITE_SPANS:
        transformed[owner]=instrument_sprite_capture(files[owner].decode(),owner).encode()
    for owner in hse_owner.SPANS:
        transformed[owner]=hse_owner.instrument(transformed[owner].decode(),owner).encode()
    for owner in hse_dma.OWNERS:
        transformed[owner]=hse_dma.instrument(transformed[owner].decode(),owner).encode()
    event_owner = 'unit_0025.cpp'
    event_source = transformed[event_owner].decode()
    for pc, transfer in ((0x195d4c, 'if (ps2::at1_event::size(c)) return;'),
                         (0x195da0, 'if (ps2::at1_event::load(c)) goto L_00196014;')):
        label = f'L_{pc:08X}:\n'
        event_source = event_source.replace(label, label + '    ' + transfer + '\n', 1)
    transformed[event_owner] = ('#include "at1_event_script.hpp"\n' + event_source).encode()
    transformed[EVENT_VM_OWNER] = instrument_story_event_order(
        instrument_event_vm(transformed[EVENT_VM_OWNER].decode())).encode()
    for owner in model_resource.SPANS:
        transformed[owner]=model_resource.instrument(transformed[owner].decode(),owner).encode()
    for name in ITEM_EFFECT_HOOKS:
        transformed[name] = instrument_item_effects(transformed[name].decode(), name).encode()
    transformed[TENBA_RETURN_OWNER] = instrument_tenba_return(transformed[TENBA_RETURN_OWNER])
    pickup = actual['field_pickup_owner']
    transformed[pickup] = instrument_field_pickup(transformed[pickup])
    receipt=dict(format='at1-resource-aot-output-v1',input=actual,
        instrumenter_sha256=sha(Path(__file__).read_bytes()),
        adapter_sources=adapter_sources,
        files={n:sha(b) for n,b in transformed.items()},
        hooks={**{f'{pc:08X}':'dormant model lifetime '+call+'; no DMA/render/input admission' for rows in model_resource.SITES.values() for pc,call in rows.items()}, '0010694C':'dormant source-kind PATH3 normal DMA scope, no route change',
               '00126790':'bounded provisional simple-sprite append range',
               '00125C00':'dormant HSE reset epoch invalidation/completion, no scene admission',
               '001DB6E8':'dormant bounded HSE wrapper scope, no live presentation',
               f"{LOADER['loader_start']:08X}":'handled pre-prologue or unchanged original fallthrough',
               f"{LOADER['continuation']:08X}":'actual guest allocator completion -> original epilogue '+f"{LOADER['epilogue']:08X}",
               '001970B8':'defer the Ocarina handoff and second install until their original predecessors',
               '0019B548':'use the authored Tenba return only for the blocked EVD 81 landing',
               '001963FC':'first installation lesson is not displaced by pending follow-up dialogue',
               '001BE81C':'defer the memorial stone action until its original field event completes',
               '00195D4C':'named PC event file size for the original campaign allocator',
               '00195DA0':'load named PC event and publish native dialogue, choices and command streams',
               '001037F0':'native LZR token engine and serialized partial-run continuations; original diagnostic/epilogue retained',
               **{f'{pc:08X}':'native live scene actor registry query; original lifecycle and resumed loops retained' for pc in SCENE_QUERIES},
               '00127F08':'opt-in actor packed sprite producer ownership begin; no guest mutation',
               '00128728':'opt-in owned sprite packet/transform evidence; not GPU identity',
               '00127ABC':'serialized source actor phase initialization before the original prologue',
               '00127CA4':'source-owned actor geometry and pose before projection',
               '00127EE0':'ordered resident actor submission after original material callbacks',
               '00127EFC':'serialized actor submission continuation after material flush',
               '0015C000':'native Qmap sprite continuation owner; no projected scratch or packet geometry',
               **{pc:'persistent Qmap local geometry and GPU projection with original material continuations'
                  for pc in ('0015C33C','0015CAD0','0015D184','0015D848')},
               '0015F730':'source Qmap scene traversal and preserved game callbacks',
               '003DBF5C':'retire native geometry at actual SDK allocation free before coalescing',
               **{f'{pc:08X}':'source-owned field camera publication/cut; original simulation and view stores retained'
                  for pc,_,_ in FIELD_CAMERA_HOOKS},
               '00342308':'exact battle camera world pose publication after original look-at constructor',
               '001B248C':'opt-in immutable scene evidence begin; unchanged guest draw',
               '001B24B0':'opt-in immutable scene evidence end; no replay/interpolation',
               **{f'{pc:08X}': 'native Event VM '+name for pc, _, _, name, _, _ in EVENT_VM_BODIES},
               **{f'{pc:08X}': 'native campaign item effects: '+call for pc, _, call in ITEM_EFFECT_HOOKS.values()},
               **{f'{pc:08X}':'native memset owner, including tails and serialized '+name+' continuation'
                  for pc, (_, name) in MEMSET_CONTINUATIONS.items()},
               **{f'{pc:08X}':'complete native strlen, terminal scan and serialized '+name+' continuation'
                  for pc, (_, name) in STRLEN_CONTINUATIONS.items()}},
        allocator={'pc':f"{LOADER['allocator_start']:08X}",'unit':allocator_unit,
                   'entry':LOADER['allocator_entry'],'continuation':f"{LOADER['continuation']:08X}"},
        scope='manifest-bound logical TIM2, complete native LZR token execution, live scene actor queries, item effect state, event stream preparation and native strlen/memset loops; original allocation, preemption checkpoints, GS and raw .lzr ownership retained')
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



