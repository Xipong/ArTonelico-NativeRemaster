#!/usr/bin/env python3
"""Compose the direct ordinary-name seam onto exact retail generated AOT.

No dispatcher patch, original input mutation or whole-binary regeneration.
Requires existing UI/text hooks. Bind the complete input inventory, ELF and the
reviewed complete name-consumer unit; fresh disjoint output only.
"""
from __future__ import annotations
import argparse
import hashlib
import json
from pathlib import Path
import re
import shutil
import struct
from compile_native_text_overlay import BINDING, load_json
from compile_native_ui_text import load_segments
from instrument_text_units import inventory

HOOKS = {0x116588: ('set32(c.r[29], c.r[29].w[0] - 2224u);', 0x27bdf750)}
PREFIX = '#include "at1_name_text.hpp"\n'
ENTRY = '    if (ps2::at1_name_text::draw_high(c) == 2) return;\n'
WIDTH_OP = '    set32(c.r[15], ld32((c.r[21].w[0] + 16u)));\n'
WIDTH_REPLACEMENT = '    set32(c.r[15], ps2::at1_name_text::frame_width_pixels(c, ld32((c.r[21].w[0] + 16u))));\n'
WIDTH_PREFIX = '    st32((c.r[29].w[0] + 1720u), c.r[13].w[0]);\n'
WIDTH_SUFFIX = '    set32(c.r[15], c.r[15].w[0] << 4);\n'
REVIEWED_UNITS = {
    '54a7949da91f9bf48d99fa5b0fcc4754b7656c11ed64c233ce1283999ef01c69',
    '09d1c6bd635099f8e36f14de4d8a10f6f31e50e532921bc88648a0137f513533',
}
SOURCE_WORDS = {
    0x13ffb4: 0x25efffff, 0x13ffb8: 0xa5cf0068,
    0x1401e4: 0x0c046418, 0x119060: 0x27bdfff0,
    0x119074: 0x0c0458ec, 0x1163ec: 0x0c045962,
    0x116588: 0x27bdf750, 0x117164: 0x8eaf0018,
    0x117da4: 0x8eaf0010, 0x117da8: 0x000f7900, 0x117dac: 0xafaf06a8,
    0x116510: 0x27bdffe0, 0x117638: 0x0c04c8cf,
    0x11763c: 0x00000000, 0x117640: 0x10000668, 0x117644: 0x8eaf001c,
    0x13233c: 0x27bdf790, 0x131440: 0x27bdffe0,
    0x968110: 0x118b58, 0x96814c: 0x117164,
}

def sha(b): return hashlib.sha256(b).hexdigest()

def reviewed_original(source):
    """Recover the complete reviewed name/list predecessor without rewriting it."""
    if sha(source.encode()) in REVIEWED_UNITS:
        return source
    if source.startswith('#include "at1_desktop_pointer.hpp"\n'):
        import instrument_recipe_pointer_units as recipe
        raw = recipe.desktop_row_original(source)
    else:
        import instrument_widescreen_units as wide
        raw = wide.composition_original('unit_0005.cpp', source)
    if sha(raw.encode()) not in REVIEWED_UNITS:
        raise ValueError('unreviewed complete name consumer unit')
    return raw


def reviewed_predecessor(source):
    try:
        reviewed_original(source)
        return True
    except ValueError:
        return False

def consumer(source):
    width = WIDTH_PREFIX + WIDTH_OP + WIDTH_SUFFIX
    if source.count(width) != 1:
        raise ValueError('exact type-25 name width read drift')
    source = source.replace(width, WIDTH_PREFIX + WIDTH_REPLACEMENT + WIDTH_SUFFIX, 1)
    return PREFIX + source.replace('L_00116588:\n', 'L_00116588:\n'+ENTRY, 1)


def consumer_original(source):
    if not source.startswith(PREFIX) or source.count(ENTRY)!=1 or source.count(WIDTH_REPLACEMENT)!=1:
        raise ValueError('label stage requires canonical complete name producer')
    original = source[len(PREFIX):].replace('L_00116588:\n'+ENTRY, 'L_00116588:\n', 1)
    original = original.replace(WIDTH_REPLACEMENT, WIDTH_OP, 1)
    if consumer(original)!=source:
        raise ValueError('label canonical name round-trip drift')
    return original



def input_source_identity():
    # Preserve explicit spec imports: load only the exact adjacent helper.
    import importlib.util
    spec = importlib.util.spec_from_file_location(
        '_at1_instrument_input_identity', Path(__file__).with_name('instrument_input_identity.py'))
    helper = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(helper)
    return helper

def snapshot(folder, elf):
    folder, elf = Path(folder), Path(elf)
    data = elf.read_bytes()
    if sha(data) != BINDING['elf_sha256']:
        raise ValueError('unsupported actual name ELF')
    segments = load_segments(data)
    for pc, word in SOURCE_WORDS.items():
        offsets = [off+pc-va for off, va, size, _ in segments if va <= pc and pc+4 <= va+size]
        if len(offsets) != 1 or struct.unpack_from('<I', data, offsets[0])[0] != word:
            raise ValueError(f'name source instruction/data drift {pc:08X}')
    files = inventory(folder)
    if files.get('unit_0005.cpp') not in REVIEWED_UNITS:
        source = (folder/'unit_0005.cpp').read_text()
        # Reapply is a separate useful error; never accept unknown source merely
        # because a caller generated a fresh inventory for it.
        if 'at1_name_text::draw_high' in source:
            raise ValueError('name input already instrumented')
        # UI now owns the original list loop in this same unit. Authenticate
        # its exact ELF-derived prefix/insertion, then the complete predecessor;
        # do not add a fresh output hash as a substitute for producer proof.
        import instrument_ui_text_units as ui
        profile = ui.active_profile()
        page = ui.system_page_binding(profile, profile.validate(data))
        prefix = '#include "at1_system_menu.hpp"\n' + ui.system_page_prefix(page)
        insertion = 'L_001163E4:\n' + ui.native_list_insertion()
        if not source.startswith(prefix) or source.count(insertion) != 1:
            raise ValueError('unreviewed complete name consumer unit')
        predecessor = ui.native_list_original(source[len(prefix):])
        if (not reviewed_predecessor(predecessor) or
                prefix + ui.instrument_native_list(predecessor) != source):
            raise ValueError('unreviewed complete name consumer unit')
    return {'format': 'at1-name-unit-input-v1', 'elf_sha256': sha(data), 'files': files,
            'source_identity': input_source_identity().capture(Path(__file__).resolve().parents[1], 'name_text')}

def instrument(folder, output, elf, binding):
    folder, output = Path(folder), Path(output)
    if output.exists() or output.is_symlink(): raise ValueError('refusing existing name output')
    if output.resolve().is_relative_to(folder.resolve()) or folder.resolve().is_relative_to(output.resolve()):
        raise ValueError('name input/output overlap')
    input_source_identity().require_current(binding)
    if binding != snapshot(folder, elf): raise ValueError('name generated source binding drift')
    files = {n: (folder/n).read_bytes() for n in binding['files']}
    if {n: sha(b) for n,b in files.items()} != binding['files']:
        raise ValueError('name input changed during copy')
    sources = {n: b.decode() for n,b in files.items() if n.endswith('.cpp')}
    for pc in (0x13233c,0x1324fc):
        marker = f'if (ps2::at1_ui_text::observe(c, 0x{pc:08X}u)) return;'
        if sum(t.count(marker) for t in sources.values()) != 1:
            raise ValueError('name stage requires existing native UI hooks')
    src = sources['unit_0005.cpp']
    label='L_00116588:\n'
    if src.count(label)!=1: raise ValueError('name entry label drift')
    tail=src.split(label,1)[1]
    tail=re.sub(r'^    probe\(c, 0x00116588u\);\n','',tail,count=1)
    if not tail.startswith('    '+HOOKS[0x116588][0]+'\n'):
        raise ValueError('name entry operation drift')

    src=consumer(src)
    transformed=dict(files);transformed['unit_0005.cpp']=src.encode()
    project=Path(__file__).resolve().parents[1]
    # Keep the optional campaign IDs and their fill colors in the same order
    # as the native table. The translated Unicode is part of the module hash.
    name_source=(project/'native/at1_name_text.cpp').read_text(encoding='utf-8')
    campaign=re.search(r'constexpr CampaignName campaign_names\[\]=\{(.*?)\};',name_source,re.S)
    if not campaign:
        raise ValueError('missing campaign speaker table')
    campaign_rows=[(int(ident),int(fill,16)) for ident,fill in
                   re.findall(r'\{(\d+),(0x[0-9a-f]+),U"',campaign[1])]
    receipt={'format':'at1-name-unit-output-v1','input':binding,
             'instrumenter_sha256':sha(Path(__file__).read_bytes()),
             'module_sources':{n:sha((project/n).read_bytes()) for n in ('native/at1_name_text.cpp','native/at1_name_text.hpp')},
             'hooks':{'00116588':'unit_0005.cpp','00117DA4':'unit_0005.cpp'},'native_name_ids':[*range(1,11),49],
             'speaker_styles':[0,1],
             'campaign_name_candidate_ids':[ident for ident,_ in campaign_rows],
             'campaign_fill_rgb555':[fill for _,fill in campaign_rows],
             'outline':{'radius_pixels':1,'native_canvas_density':4,'speaker_em_px':24,'speaker_max_ink_width_px':114,
                        'fill_rgb555':[0x1918,0x5138,0x592e,0x2a26,0x09f8,0x2a26,0x592e,0x5138,0x65a6,0x39ce,0x09f8]},
             'files':{n:sha(b) for n,b in transformed.items()}}
    output.parent.mkdir(parents=True,exist_ok=True);output.mkdir()
    try:
        for n,b in transformed.items():
            with (output/n).open('xb') as f:f.write(b)
        (output/'at1-name-instrumentation.json').write_text(json.dumps(receipt,indent=2)+'\n')
    except BaseException:
        shutil.rmtree(output);raise
    return receipt

def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('operation',choices=('snapshot','apply'))
    p.add_argument('--input',type=Path,required=True);p.add_argument('--elf',type=Path,required=True)
    p.add_argument('--binding',type=Path,required=True);p.add_argument('--output',type=Path)
    a=p.parse_args()
    if a.operation=='snapshot':
        with a.binding.open('x') as f:json.dump(snapshot(a.input,a.elf),f,indent=2)
    else:
        if a.output is None:p.error('apply requires --output')
        r=instrument(a.input,a.output,a.elf,load_json(a.binding,4<<20));print(json.dumps({'hooks':r['hooks']}))
if __name__=='__main__':main()

