#!/usr/bin/env python3
"""Source-bound ADXT probes, native ADX decoder kernels, and mono archive playback.

Snapshot and apply to fresh output. Archive 0 keeps its music controls, loop
and replacement owners. Mono archive commands go to the PC playback owner.
"""
from __future__ import annotations
import argparse
import hashlib
import json
from pathlib import Path
import re
import shutil
import struct
from instrument_text_units import inventory
from native_sources import AUDIO_RUNTIME_ADAPTERS

ADX_PAIR_AOT_SHA256 = 'bfc80841ee279401972d3ef4e565da307d2326734c0098a56f6199a21d658271'
LOOP_HOOKS = {3808580: ('unit_00A8.cpp', 3808632, '5968960d15df9fc92717943a03193265ba875e4676f3d737293d01112361ce20', '7a8bbfe2fd6efe79c410a37ac680deec212d2709712b686b1cd0d306431d940c', 3752853552), 3844480: ('unit_00AA.cpp', 3844524, '5c7af4c4cfaf4a348ac51d4abf365295df9506e4753506fc9d3b5df24fe19130', '3fd0fb50a3266e91049bf03575f56037c024b8e6719bdb2a082de16e8ceb2e35', 666763216), 3844616: ('unit_00AA.cpp', 3844664, '5a9d98e592fc0b69c090cdcf1c6dd0646b1168c190b4164a3dabae186467f9ee', '4ce4dc7896b75c07a0dd2b59998704cc9de8ab7a2afc01a8106d2f4cfbe47d15', 1006960699), 3844664: ('unit_00AA.cpp', 3844716, 'a4962df919037a785730482050e8b54741f7eddac06a30a4464b652c3516a90d', 'a0f177298c90aa6648d1adca1217163ada7632abb30c8aba4967b3804a9682d5', 666763184), 3845024: ('unit_00AA.cpp', 3845040, '0e2e0f4e7d7186da9d0c12e4e7fd25c003bbd514583dc42a26b8e8d2c9b5c5e6', '2d85c57a326fa2c8fd488867634bc67bb337743e6927e3fe3acebc4302a9b397', 2384592972), 3845040: ('unit_00AA.cpp', 3845072, 'ab58891f0daf00d5e04a957d2495c7bfd9799318fd13d80835cd68e0b41b602f', '721e18f70a09f1d4ff17fc1c98475031dfd156b7a719042787cd43030fa7aec8', 3752919064)}
REPLACEMENT_HOOKS = {3806164: ('unit_00A8.cpp', 3806192, '0ea69d8eecefb19545453d18a11cb985d190a47d585e9b59f4f8db2df3dd7182', '8f2081a72a23f52e267e5aff0d2ed1b367fe0fd8a04b72f993b6c297dc55eef5', 604110849), 3806728: ('unit_00A8.cpp', 3806736, '7b5a7a72e05dcbc25124360d9bc0222b5ed77d2ca7fc06526885abea0fe79874', 'a4b898ff82ec1e33b5dc5c21a8a8c31bcdce2f5562186927f880b49db039c071', 202269460), 3774088: ('unit_00A6.cpp', 3774096, '1c099b83f78c02b095138095f0eab361bfa409212cc6963714c0ec86aa9f3b57', 'd77aa54f7a59f24b3dfb4f594c1d39ad747546d7c6aab661e425315519f1826c', 202269950)}

ADX_PAIR_ELF_SHA256 = '09913dd07d2c09eba9d3925d1f73eae988c571874c920ae6fe6570e05d703e0f'

STEREO_PAIR_AOT_SHA256 = 'ca2d1ed962823d10c1adb22529afc38d8b240c8155de10a3a39c57cbd0b5f043'
STEREO_PAIR_ELF_SHA256 = '493dcbc8bf4c3ec8d17126edaa803594e244778943c0e4c15e14a8a8db844c9d'

MONO_BLOCK_AOT_SHA256 = 'c0a528b43fc19df87bf50ca2c8bea10eb9809f1438cfbae74523f62ef2d49ce6'
MONO_BLOCK_ELF_SHA256 = 'f6660438e26bb456f89d34c45679e5ff4ca0e0db7146b5cc60d69adae5c4b547'

STEREO_BLOCK_AOT_SHA256 = '550ed47893fc51e1299f182a7e1ecbdd6eee7fe6272e96d64d61236aab25a673'
STEREO_BLOCK_ELF_SHA256 = 'eae380a0a21f55f5e3e6269566d7ea928d612cc6e1dd31355ae60f7c5069c947'

ELF_SHA256 = '2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15'
HOOKS = {
    0x1482D0: (0x27BDFFE0, 'game_play'),
    0x148348: (0x27BDFFB0, 'game_control'),
    0x148628: (0x27BDFFC0, 'game_volume'),
    0x3AA378: (0x27BDFFE0, 'StartAfs'),
    0x3AA3AC: (0xDFB00000, 'StartAfs_return'),
    0x3A7968: (0x27BDFFF0, 'Stop'),
    0x3A7984: (0xDFB00000, 'Stop_return'),
    0x3A7A58: (0x27BDFFF0, 'GetStat'),
    0x3A7A74: (0x0C0E695C, 'GetStat_result_r2'),
    0x3A8770: (0x27BDFFE0, 'SetOutVol'),
    0x3A8798: (0xDFB00000, 'SetOutVol_return'),
    0x3A9428: (0x27BDFFE0, 'SetLpFlg'),
    0x3A9450: (0xDFB00000, 'SetLpFlg_return'),
    0x3A96B0: (0x27BDFFE0, 'Pause'),
    0x3A96D8: (0xDFB00000, 'Pause_return'),
    0x3A7DD8: (0x27BDFFE0, 'GetTime'),
    0x3A7E0C: (0xDFB00000, 'GetTime_return'),
    0x3A81A8: (0x27BDFFF0, 'GetNumSmpl'),
    0x3A81C4: (0x0C0E695C, 'GetNumSmpl_result_r2'),
    0x3A9120: (0x27BDFFF0, 'IsCompleted'),
    0x3A913C: (0x0C0E695C, 'IsCompleted_result_r2'),
    0x3A93C0: (0x27BDFFF0, 'GetLpCnt'),
    0x3A93DC: (0x0C0E695C, 'GetLpCnt_result_r2'),
    0x3AA4A8: (0xDFB00020, 'StartAfs_post_state'),
}
MONO_OWNER = 'unit_0012.cpp'
MONO_HOOKS = {
    0x14801c: 'mount_only_retail_music_archive_in_cri',
    0x1480f4: 'initialize_native_mono_archives',
    0x1481dc: 'retire_native_mono_sources',
    0x148768: 'observe_native_mono_completion',
}
MONO_SPANS = (
    (0x14801c, 0x1480f4, '749ea9fcaae74297e6bb88287356c84b5229cd7eb17b5b1611d3b5ad5eb22b83', '46ea441f3a1e5c038c7d6e9edc2e49c5bd876618825a992e44da270bee9439dd'),
    (0x1480f4, 0x1481b0, '4f447f3830f5f0c17bd378edd4cb0ca7d8c5be51eae7010a0daa426a0a87bcb0', '5f4f68f29f7b63a561a354173129935dd3542867aed8075e6092b435b15f4d4d'),
    (0x1481b0, 0x14822c, '9cd37a20dd39627e68caf748fed8ced183b80eb95eabb15e86ff7227483eac25', 'd5a8f603f9c973261506edf0e26f9eacb7df0c3aaed8b84681aacac8ea8949b1'),
    (0x1482d0, 0x148348, '746bb63bb51ea8bf6e1e217d53ad85349649aa530573b25e6ed92f0640780b5d', '9fd82cb0a8df74201868b45ae161747c97c5af66c401200fd53f9fcb2744daff'),
    (0x148348, 0x148484, '6c62cc7879baad92f06c8ed368927ab785ae9f1383155aff8ec152703f2ba8a7', '667bed4bac2e9333402ac4c204c78f5b6613b3d55a94fbf527a6a9cbf3f2921b'),
    (0x148628, 0x148740, 'f0a2d5dda7a390e085746ce9e53e0942669c98913095e8ac32bdcc9ecfad0f87', '82744eead2a1c6a80a1a054b21e51c56993bd6b5f7e9ff092a32bbd43224b02a'),
    (0x148740, 0x1487f0, '5925ab5d5a4aa678d1f37ef0b11478a81fb19f784599b3f47402e651f6591689', '8bebb6582d73f83fcb5927f281510feefb1d8085d4fea9a18af60aae146aa3a8'),
)
MONO_ADAPTERS = ('native/at1_mono_audio.hpp',
                 *('upstream/runtime/' + name for name in AUDIO_RUNTIME_ADAPTERS))


def sha(b):
    return hashlib.sha256(b).hexdigest()


def mono_span(source, start, end):
    a, b = f'L_{start:08X}:\n', f'L_{end:08X}:\n'
    if source.count(a) != 1 or source.count(b) != 1:
        raise ValueError(f'native mono audio source span drift at {start:08X}')
    return source[source.index(a):source.index(b)]


def mono_volume_lut(elf):
    table = elf[0x8EF350-0xFF000:0x8F02F0-0xFF000]
    if sha(table) != 'ba7a4e40b40741d52daddb3e80bf6c55d0ddcf93df46580ba6de9ad8c5e9c138':
        raise ValueError('native mono audio retail volume table drift')
    return table


def validate_mono(source, elf):
    for lo, hi, aot, code in MONO_SPANS:
        if sha(mono_span(source, lo, hi).encode()) != aot or sha(elf[lo-0xff000:hi-0xff000]) != code:
            raise ValueError(f'native mono audio retail owner drift at {lo:08X}')
    table = elf[0x591070-0xff000:0x5910d0-0xff000]
    if sha(table) != 'a7073ebb1a30a5cbadbcba5ca2b6060433994b963edb6c70fdd4c25b41b27ee7':
        raise ValueError('native mono audio archive roster drift')
    mono_volume_lut(elf)
    for lo, hi, digest in (
            (0x3B7AB0, 0x3B7AF8, '7480e8280cdce23bbc7009b012eb032b8fb02cebe95c2d152579b85a081f8eff'),
            (0x3B7CA4, 0x3B7CE4, '615dbf7727a045d924ba47f11469e0e3bd0b25dd4d7551f1021a87e16d50f3b9'),
            (0x3B9180, 0x3B91C0, '1e08ad12e0f6eee68018df3bb78d3d05fdee19486a26215914d71ea308ef578e')):
        if sha(elf[lo-0xFF000:hi-0xFF000]) != digest:
            raise ValueError(f'native mono audio retail volume publisher drift at {lo:08X}')


def instrument_mono(source):
    opening = mono_span(source, 0x14801c, 0x1480f4)
    if opening.count('c.r[17].sd[0] < 12ll') != 1:
        raise ValueError('native mono audio archive open loop drift')
    source = source.replace(opening, opening.replace('c.r[17].sd[0] < 12ll', 'c.r[17].sd[0] < 1ll'), 1)

    retired = set()

    def replace(start, end, keep):
        nonlocal source
        previous = mono_span(source, start, end)
        current = keep(previous)
        expression = r'^L_[A-F0-9]{8}(?=:)'
        retired.update(set(re.findall(expression, previous, re.M)) -
                       set(re.findall(expression, current, re.M)))
        source = source.replace(previous, current, 1)

    def init_tail(text):
        reset = '    c.r[17].d[0] = 0ull + 0ull;\n'
        tail = text[text.rindex(reset):].replace('c.r[17].sd[0] < 4ll', 'c.r[17].sd[0] < 2ll')
        return 'L_001480F4:\n    ps2::at1_mono_audio::initialize();\n' + tail

    def destroy_tail(text):
        split = '    c.r[16].d[0] = 0ull + 0ull;\n'
        restore = '    c.r[16].d[0] = ld64((c.r[29].w[0]));\n'
        return text[:text.index(split)] + '    ps2::at1_mono_audio::reset();\n' + text[text.rindex(restore):]

    def update_tail(text):
        restore = '    c.r[16].d[0] = ld64((c.r[29].w[0]));\n'
        return 'L_00148768:\n    ps2::at1_mono_audio::heartbeat();\n' + text[text.rindex(restore):]

    replace(0x1480f4, 0x1481b0, init_tail)
    replace(0x1481dc, 0x14822c, destroy_tail)
    replace(0x148768, 0x1487f0, update_tail)
    retired_entries = {m[1] for m in re.finditer(r'^    case (\d+)u: goto (L_[A-F0-9]{8});\n', source, re.M)
                       if m[2] in retired}
    source = re.sub(r'^    case (\d+)u: goto (L_[A-F0-9]{8});\n',
                    lambda m: '' if m[2] in retired else m[0], source, flags=re.M)
    if retired.intersection(re.findall(r'goto (L_[A-F0-9]{8});', source)):
        raise ValueError('live audio branch reaches retired mono transport')
    table = re.search(r'(const std::uint16_t entries_0012\[4096\] = \{)(.*?)(\n\};)', source, re.S)
    if not table or not retired_entries.issubset(re.findall(r'\b\d+\b', table[2])):
        raise ValueError('native mono audio continuation table drift')
    updated = re.sub(r'\b\d+\b', lambda m: '0' if m[0] in retired_entries else m[0], table[2])
    source = source[:table.start(2)] + updated + source[table.end(2):]
    for pc, owner in ((0x1482d0, 'start'), (0x148348, 'control'), (0x148628, 'volume')):
        anchor = f'    ps2::at1_native_music::observe(c, 0x{pc:08X}u);\n'
        if source.count(anchor) != 1:
            raise ValueError('native mono audio wrapper witness drift')
        source = source.replace(anchor, anchor + f'    if (ps2::at1_mono_audio::{owner}(c)) return;\n', 1)
    return '#include "at1_mono_audio.hpp"\n' + source


def first_instruction(word):
    if word >> 16 == 0x27BD:
        return f'set32(c.r[29], c.r[29].w[0] - {65536-(word & 65535)}u);'
    if word == 0x0C0E695C:
        return 'c.budget -= 2;'
    return 'c.r[16].d[0] = ld64((c.r[29].w[0]' + (' + 32u' if word == 0xDFB00020 else '') + '));'


def snapshot(folder, elf):
    data = Path(elf).read_bytes()
    if sha(data) != ELF_SHA256:
        raise ValueError('unsupported actual ELF')
    for pc, (word, _) in HOOKS.items():
        if struct.unpack_from('<I', data, pc-0xFF000)[0] != word:
            raise ValueError('source instruction drift')
    if sha(data[0x3bfeb8-0xff000:0x3bff68-0xff000]) != ADX_PAIR_ELF_SHA256:
        raise ValueError('ADX pair instruction drift')
    if sha(data[0x3c04e8-0xff000:0x3c0658-0xff000]) != STEREO_PAIR_ELF_SHA256:
        raise ValueError('stereo ADX pair instruction drift')
    if sha(data[0x3bfe58-0xff000:0x3bff7c-0xff000]) != MONO_BLOCK_ELF_SHA256:
        raise ValueError('mono ADX block instruction drift')
    if sha(data[0x3c0418-0xff000:0x3c0674-0xff000]) != STEREO_BLOCK_ELF_SHA256:
        raise ValueError('stereo ADX block instruction drift')
    for pc, (_, end, _, digest, _) in (REPLACEMENT_HOOKS | LOOP_HOOKS).items():
        if sha(data[pc-0xff000:end-0xff000]) != digest:
            raise ValueError('replacement hook ELF drift')
    # Source .data table: ordinal 0 really is STREAM, 1 is SSE; not display titles.
    if struct.unpack_from('<I', data, 0x591070-0xFF000)[0] != 0x98DD58:
        raise ValueError('source AFS table drift')
    validate_mono((Path(folder) / MONO_OWNER).read_text(encoding='utf-8'), data)
    return {'format': 'at1-audio-input-v1', 'elf_sha256': sha(data), 'files': inventory(folder)}


def instrument(folder, output, elf, binding):
    folder, output = Path(folder), Path(output)
    if output.exists() or output.is_symlink():
        raise ValueError('existing output refused')
    if output.resolve().is_relative_to(folder.resolve()) or folder.resolve().is_relative_to(output.resolve()):
        raise ValueError('input/output overlap')
    if binding != snapshot(folder, elf):
        raise ValueError('source/generated binding drift')
    files = {name: (folder/name).read_bytes() for name in binding['files']}
    if {n: sha(b) for n, b in files.items()} != binding['files']:
        raise ValueError('input changed during copy')
    if any(b'at1_native_music' in b for b in files.values()):
        raise ValueError('already instrumented')
    # Validate the whole block before inserting its nested pair hook.
    original = files['unit_00AF.cpp'].decode('utf-8')
    block_start = 'L_003BFE58:\n'
    block_end = '    set32(c.r[10], c.r[10].w[0] + 1u);\n'
    if original.count(block_start) != 1:
        raise ValueError('mono ADX block label missing/duplicated')
    block_body = original.split(block_start,1)[1].split(block_end,1)[0]
    if sha(block_body.encode()) != MONO_BLOCK_AOT_SHA256:
        raise ValueError('mono ADX block generated source drift')
    stereo_original = files['unit_00B0.cpp'].decode('utf-8')
    stereo_start = 'L_003C0418:\n'
    stereo_end = '    set32(c.r[6], ld32((c.r[29].w[0] + 20u)));\n'
    if stereo_original.count(stereo_start) != 1:
        raise ValueError('stereo ADX block label missing/duplicated')
    stereo_body = stereo_original.split(stereo_start,1)[1].split(stereo_end,1)[0]
    if sha(stereo_body.encode()) != STEREO_BLOCK_AOT_SHA256:
        raise ValueError('stereo ADX block generated source drift')
    for pc, (unit, end, digest, _, _) in (REPLACEMENT_HOOKS | LOOP_HOOKS).items():
        text=files[unit].decode('utf-8')
        start_label,end_label=f'L_{pc:08X}:\n',f'L_{end:08X}:\n'
        if text.count(start_label)!=1 or text.count(end_label)!=1:
            raise ValueError('replacement label missing/duplicated')
        body=start_label+text.split(start_label,1)[1].split(end_label,1)[0]
        if sha(body.encode())!=digest:
            raise ValueError('replacement AOT label drift')
    hooks = {}
    for pc, (word, name) in HOOKS.items():
        label = f'L_{pc:08X}:\n'
        found = [(n, b) for n, b in files.items() if re.fullmatch(r'unit_[0-9A-F]{4}\.cpp', n) and label.encode() in b]
        if len(found) != 1 or found[0][1].count(label.encode()) != 1:
            raise ValueError('missing/duplicate hook label '+label.strip())
        n, raw = found[0]
        text = raw.decode('utf-8')
        # Other owners may have inserted a void probe; retain it, never skip it.
        after = text.split(label, 1)[1]
        after = re.sub(r'^    probe\(c, 0x'+f'{pc:08X}'+r'u\);\n', '', after, count=1)
        if not after.startswith('    '+first_instruction(word)+'\n'):
            raise ValueError('generated first instruction drift '+label.strip())
        text = text.replace(label, label+f'    ps2::at1_native_music::observe(c, 0x{pc:08X}u);\n', 1)
        if '#include "at1_native_music.hpp"' not in text:
            if not text.startswith('#include "units.hpp"\n'):
                raise ValueError('generated include drift')
            text = '#include "at1_native_music.hpp"\n'+text
        files[n] = text.encode()
        hooks[f'{pc:08X}'] = {'file': n, 'name': name, 'source_instruction': f'{word:08X}'}
    # Replacement is independent of passive trace and disabled unless configured.
    for pc in (0x3AA378,0x3AA4A8,0x3AA3AC,0x3A7968):
        for name,raw in list(files.items()):
            label=f'L_{pc:08X}:\n'.encode()
            if label in raw:
                files[name]=raw.replace(label,label+f'    ps2::at1_native_music::replacement_observe(c, 0x{pc:08X}u);\n'.encode(),1)
    for pc,(name,end,aot_digest,elf_digest,word) in (REPLACEMENT_HOOKS | LOOP_HOOKS).items():
        text=files[name].decode('utf-8')
        label=f'L_{pc:08X}:\n'
        text=text.replace(label,label+f'    ps2::at1_native_music::replacement_observe(c, 0x{pc:08X}u);\n',1)
        if '#include "at1_native_music.hpp"' not in text:
            text='#include "at1_native_music.hpp"\n'+text
        files[name]=text.encode()
        hooks[f'{pc:08X}']={'file':name,'name':'opt_in_replacement_witness','source_instruction':f'{word:08X}',
            'source_sha256':elf_digest,'generated_sha256':aot_digest}
    # Read-only diagnostics are independently opt-in with an inline early branch.
    for pc in (0x3AA378,0x3AA4A8,0x3AA3AC,0x3A7968,0x3A1608,0x399688,*LOOP_HOOKS):
        label=f'L_{pc:08X}:\n'
        for name,raw in list(files.items()):
            if label.encode() not in raw: continue
            text=raw.decode().replace(label,label+f'    if (ps2::at1_native_music::loop_capture_enabled) ps2::at1_native_music::loop_capture_observe(c, 0x{pc:08X}u);\n',1)
            if '#include "at1_native_music.hpp"' not in text:text='#include "at1_native_music.hpp"\n'+text
            files[name]=text.encode()
            if pc in LOOP_HOOKS:
                _,end,aot_digest,elf_digest,word=LOOP_HOOKS[pc]
                hooks[f'{pc:08X}']={'file':name,'name':'opt_in_loop_capture','source_instruction':f'{word:08X}',
                    'source_sha256':elf_digest,'generated_sha256':aot_digest}
    name = 'unit_00AF.cpp'
    text = files[name].decode('utf-8')
    start, end = 'L_003BFEB8:\n', 'L_003BFF68:\n'
    if text.count(start) != 1 or text.count(end) != 1:
        raise ValueError('ADX pair labels missing/duplicated')
    body = text.split(start, 1)[1].split(end, 1)[0]
    if sha(body.encode()) != ADX_PAIR_AOT_SHA256:
        raise ValueError('ADX pair generated source drift')
    text = text.replace(start, start +
        '    if (ps2::at1_native_music::decode_adx_pair(c)) goto L_003BFF68;\n', 1)
    if '#include "at1_native_music.hpp"' not in text:
        text = '#include "at1_native_music.hpp"\n' + text
    files[name] = text.encode()
    hooks['003BFEB8'] = {'file': name, 'name': 'native_adx_pair',
                        'source_sha256': ADX_PAIR_ELF_SHA256,
                        'generated_sha256': ADX_PAIR_AOT_SHA256}
    text = files['unit_00AF.cpp'].decode('utf-8')
    tail = 'L_003BFF68:\n'
    if text.count(tail) != 1:
        raise ValueError('mono ADX tail missing/duplicated')
    before, after = text.split(tail,1)
    if block_end not in after:
        raise ValueError('mono ADX block continuation missing')
    after = after.replace(block_end, 'AT1_ADX_MONO_BLOCK_DONE:\n'+block_end,1)
    text = (before+tail+after).replace(block_start,block_start+
        '    if (ps2::at1_native_music::decode_adx_mono_block(c)) goto AT1_ADX_MONO_BLOCK_DONE;\n',1)
    files['unit_00AF.cpp'] = text.encode()
    hooks['003BFE58'] = {'file':'unit_00AF.cpp','name':'native_adx_mono_block',
                        'source_sha256':MONO_BLOCK_ELF_SHA256,
                        'generated_sha256':MONO_BLOCK_AOT_SHA256}
    name = 'unit_00B0.cpp'
    text = files[name].decode('utf-8')
    start, end = 'L_003C04E8:\n', 'L_003C0658:\n'
    if text.count(start) != 1 or text.count(end) != 1:
        raise ValueError('stereo ADX pair labels missing/duplicated')
    body = text.split(start, 1)[1].split(end, 1)[0]
    if sha(body.encode()) != STEREO_PAIR_AOT_SHA256:
        raise ValueError('stereo ADX pair generated source drift')
    text = text.replace(start, start +
        '    if (ps2::at1_native_music::decode_adx_stereo_pair(c)) goto L_003C0658;\n', 1)
    if '#include "at1_native_music.hpp"' not in text:
        text = '#include "at1_native_music.hpp"\n' + text
    files[name] = text.encode()
    hooks['003C04E8'] = {'file': name, 'name': 'native_adx_stereo_pair',
                        'source_sha256': STEREO_PAIR_ELF_SHA256,
                        'generated_sha256': STEREO_PAIR_AOT_SHA256}
    text = files['unit_00B0.cpp'].decode('utf-8')
    tail = 'L_003C0658:\n'
    if text.count(tail) != 1:
        raise ValueError('stereo ADX tail missing/duplicated')
    before, after = text.split(tail,1)
    if stereo_end not in after:
        raise ValueError('stereo ADX block continuation missing')
    after = after.replace(stereo_end,'AT1_ADX_STEREO_BLOCK_DONE:\n'+stereo_end,1)
    text = (before+tail+after).replace(stereo_start,stereo_start+
        '    if (ps2::at1_native_music::decode_adx_stereo_block(c)) goto AT1_ADX_STEREO_BLOCK_DONE;\n',1)
    files['unit_00B0.cpp'] = text.encode()
    hooks['003C0418'] = {'file':'unit_00B0.cpp','name':'native_adx_stereo_block',
                        'source_sha256':STEREO_BLOCK_ELF_SHA256,
                        'generated_sha256':STEREO_BLOCK_AOT_SHA256}
    files[MONO_OWNER] = instrument_mono(files[MONO_OWNER].decode()).encode()
    elf_data = Path(elf).read_bytes()
    hooks.update({f'{pc:08X}': {'file': MONO_OWNER, 'name': name,
                              'source_instruction': f'{struct.unpack_from("<I", elf_data, pc-0xff000)[0]:08X}'}
                  for pc, name in MONO_HOOKS.items()})
    project = Path(__file__).resolve().parents[1]
    result = {'format': 'at1-audio-native-block-v8', 'input': binding, 'hooks': hooks,
              'instrumenter_sha256': sha(Path(__file__).read_bytes()),
              'adapter_sources': {n: sha((project/n).read_bytes()) for n in
                                  ('native/at1_native_music.hpp', 'native/at1_native_music.cpp', 'native/at1_audio_contract.hpp', 'native/at1_audio_codec.hpp', 'native/at1_audio_trace.hpp', 'native/at1_audio_loop_contract.hpp',
                                   'native/at1_audio_guest_read.inc', 'native/at1_audio_trace.inc',
                                   'native/at1_audio_replacement.inc', 'native/at1_audio_loop.inc', 'native/at1_audio_adx.inc',
                                   *MONO_ADAPTERS)},
              'files': {n: sha(b) for n, b in files.items()}}
    output.parent.mkdir(parents=True, exist_ok=True)
    output.mkdir()
    try:
        for n, b in files.items():
            with (output/n).open('xb') as f:
                f.write(b)
        (output/'at1-audio-instrumentation.json').write_text(json.dumps(result, indent=2)+'\n')
    except BaseException:
        shutil.rmtree(output)  # only our newly-created destination
        raise
    return result


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('operation', choices=('snapshot', 'apply'))
    ap.add_argument('--input', type=Path, required=True)
    ap.add_argument('--elf', type=Path, required=True)
    ap.add_argument('--binding', type=Path, required=True)
    ap.add_argument('--output', type=Path)
    a = ap.parse_args()
    if a.operation == 'snapshot':
        with a.binding.open('x') as f:
            json.dump(snapshot(a.input, a.elf), f, indent=2)
    else:
        if a.output is None:
            ap.error('apply requires --output')
        result = instrument(a.input, a.output, a.elf, json.loads(a.binding.read_text()))
        print(json.dumps({'hooks': len(result['hooks']), 'output_files': len(result['files'])}))


if __name__ == '__main__':
    main()

