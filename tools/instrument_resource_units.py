#!/usr/bin/env python3
"""Add handled/fallthrough to the actual retail resource loader in fresh AOT output.

No runtime dispatch observer and no host allocator. Enter the original loader
frame, invoke real AOT allocator unit_0000 entry69 (0x100388), then resume at
original 0x10243c. Pending frame survives normal depth/budget unwinds. Native
completion explicitly skips read/decode into the original restoring epilogue.
All original fallthrough statements remain intact. Parent owns build/export.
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
STRLEN_LOOPS = {0x3d70dc: 16, 0x3d7158: 8, 0x3d7178: 1}
LZR_WRAPPER_SHA256 = 'e602bbd1f1cda6c876d43c5353eb82c106ce127cf76623ad4ee7dc49fc612ea5'


from instrument_scene_units import (
    SCENE_OWNER, SCENE_QUERIES, CAPTURE_OWNER, CAPTURE_SPANS, SPRITE_SPANS,
    block, sprite_block, instrument_sprite_capture, inverse_sprite_capture,
    instrument_scene_capture, inverse_scene_capture,
    instrument_scene_registry, inverse_scene_registry,
)


def validate(files, elf):
    if profiles.load_profile()!=PROFILE:
        raise ValueError('resource profile changed; reload instrumenter')
    profiles.validate_manifest(Path(__file__).resolve().parents[1])
    data = resources.bound_elf(elf)
    image = profiles.validate_elf(data, PROFILE)
    for pc, word in WORDS.items():
        if image.u32(pc)!=word:
            raise ValueError('resource ELF instruction binding')
    if RECEIPT in files or any(any(marker in b for marker in (b'at1_native_resources', b'at1_native_lzr', b'at1_native_strings', b'at1_native_memory', b'at1_scene_registry', b'at1_scene_capture', b'at1_hse_owner_hooks', b'at1_hse_dma_hooks', b'at1_model_resource_hooks'))
                              for n,b in files.items() if n.endswith(('.cpp','.hpp'))):
        raise ValueError('already resource-instrumented')
    text = files[OWNER].decode('utf-8')
    if (sha(block(text,LOADER['loader_start'],LOADER['loader_end']).encode())!=LOADER_SHA256 or
            sha(block(text,LOADER['allocator_start'],LOADER['allocator_end']).encode())!=ALLOCATOR_SHA256):
        raise ValueError('pinned original loader/allocator body drift')
    if (sha(block(text,0x1037bc,0x1039c4).encode()) != LZR_DECODER_SHA256 or
            sha(block(text,0x1039c4,0x103ac4).encode()) != LZR_WRAPPER_SHA256):
        raise ValueError('pinned original LZR decoder/wrapper body drift')
    instrument_scene_capture(files[CAPTURE_OWNER].decode('utf-8'))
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
    for pc in (*STRLEN_LOOPS,0x3d5bb8):
        label=f'L_{pc:08X}:\n'.encode()
        if sum(data.count(label) for name,data in files.items() if name.endswith('.cpp')) != 1:
            raise ValueError('duplicate strlen label across units')
    for pc, entry in ((LOADER['loader_start'],LOADER['loader_entry']),
                      (LOADER['allocator_start'],LOADER['allocator_entry']),
                      (LOADER['continuation'],LOADER['continuation_entry'])):
        # Actual entry numbers are part of the generated call/depth contract.
        if text.count(f'case {entry}u: goto L_{pc:08X};')!=1:
            raise ValueError('resource direct-entry mapping drift')
    for pc, entry in ((0x1037bc,516), (0x1037f0,517), (0x1039c4,523), (0x103a4c,525), (0x103a80,526)):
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
        hse_owner={f'{v[0]:08X}': {'aot_sha256':v[2], 'elf_sha256':v[3]} for v in hse_owner.SPANS.values()},
        hse_dma={f'{v[0]:08X}': {'aot_sha256':v[2], 'elf_sha256':v[3]} for v in hse_dma.SPANS.values()},
        scene_registry={f'{pc:08X}': {'aot_sha256': v[3], 'elf_sha256': v[4]} for pc, v in SCENE_QUERIES.items()},
        resource_profile_sha256=sha(profiles.DEFAULT_PROFILE.read_bytes()))


def instrument(folder, output, elf, binding=None):
    folder, output = plain_path(folder), plain_path(output)
    if output.exists() or output.is_relative_to(folder) or folder.is_relative_to(output):
        raise ValueError('fresh non-overlapping OWNED output required')
    files = read_inputs(folder)
    project=Path(__file__).resolve().parents[1]
    adapter_sources = profiles.adapter_sources(project)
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
    text=text.replace('L_001037F0:\n','L_001037F0:\n'
        '    if (ps2::at1_native_lzr::decode_tokens(c)) { goto L_001039AC; }\n',1)
    transformed=dict(files)
    transformed[OWNER]=('#include "at1_native_resources.hpp"\n#include "at1_native_lzr.hpp"\n'+text).encode()
    strings=files[STRINGS_OWNER].decode('utf-8')
    for pc,stride in STRLEN_LOOPS.items():
        label=f'L_{pc:08X}:\n'
        strings=strings.replace(label,label+f'    ps2::at1_native_strings::skip_nonzero(c, {stride}u);\n',1)
    strings=strings.replace('L_003D5BB8:\n','L_003D5BB8:\n    ps2::at1_native_memory::fill_blocks(c);\n',1)
    transformed[STRINGS_OWNER]=('#include "at1_native_strings.hpp"\n#include "at1_native_memory.hpp"\n'+strings).encode()
    transformed[SCENE_OWNER]=instrument_scene_registry(files[SCENE_OWNER].decode()).encode()
    transformed[CAPTURE_OWNER]=instrument_scene_capture(files[CAPTURE_OWNER].decode()).encode()
    for owner,*_ in SPRITE_SPANS:
        transformed[owner]=instrument_sprite_capture(files[owner].decode(),owner).encode()
    for owner in hse_owner.SPANS:
        transformed[owner]=hse_owner.instrument(transformed[owner].decode(),owner).encode()
    for owner in hse_dma.OWNERS:
        transformed[owner]=hse_dma.instrument(transformed[owner].decode(),owner).encode()
    for owner in model_resource.SPANS:
        transformed[owner]=model_resource.instrument(transformed[owner].decode(),owner).encode()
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
               '001037F0':'bounded native LZR tokens with original CPU/cycle state -> 001039AC or unchanged token boundary',
               **{f'{pc:08X}':'native live scene actor registry query; original lifecycle and resumed loops retained' for pc in SCENE_QUERIES},
               '00127F08':'opt-in actor packed sprite producer ownership begin; no guest mutation',
               '00128728':'opt-in owned sprite packet/transform evidence; not GPU identity',
               '001B248C':'opt-in immutable scene evidence begin; unchanged guest draw',
               '001B24B0':'opt-in immutable scene evidence end; no replay/interpolation',
               '003D5BB8':'bounded native memset blocks; original terminal/preemption continuation',
               **{f'{pc:08X}':'bounded native strlen nonzero chunks; original terminal/preemption continuation' for pc in STRLEN_LOOPS}},
        allocator={'pc':f"{LOADER['allocator_start']:08X}",'unit':allocator_unit,
                   'entry':LOADER['allocator_entry'],'continuation':f"{LOADER['continuation']:08X}"},
        scope='manifest-bound logical TIM2, general LZR tokens, live scene actor queries and native strlen/memset loops; original allocation, preemption, GS and raw .lzr ownership retained')
    if profiles.adapter_sources(project)!=adapter_sources:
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
    for name in ('input','elf','output','binding'):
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
        result=instrument(a.input,a.output,a.elf,load_binding(a.binding) if a.binding else None)
    print(json.dumps({'format':result['format'],'files':len(result['files'])}))


if __name__=='__main__':
    main()



