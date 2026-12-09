#!/usr/bin/env python3
"""Compose the direct ordinary-name seam onto exact retail generated AOT.

No dispatcher patch, original input mutation or whole-binary regeneration.
Requires existing UI/text hooks. Bind the complete input inventory, ELF and the
reviewed complete name-consumer unit; fresh disjoint output only.
"""
from __future__ import annotations
import json
from pathlib import Path
import re
from aot_stage import AotProducer, ELF_SHA256, require_retail_elf, bound_stage_cli, file_hashes, load_sibling, read_inputs, sha

input_identity = load_sibling(__file__, 'instrument_input_identity')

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

def reviewed_original(source):
    """Recover the complete reviewed name/list predecessor without rewriting it."""
    if sha(source.encode()) in REVIEWED_UNITS:
        return source
    if source.startswith('#include "input/desktop/coordinator.hpp"\n'):
        import instrument_recipe_pointer_units as recipe
        raw = recipe.recipe_original('unit_0005.cpp', source)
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



def snapshot(folder, elf):
    return input_binding(read_inputs(folder), elf)


def input_binding(inputs, elf):
    data = require_retail_elf(Path(elf).read_bytes())
    files = file_hashes(inputs)
    if files.get('unit_0005.cpp') not in REVIEWED_UNITS:
        source = inputs['unit_0005.cpp'].decode()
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
    return {'format': 'at1-name-unit-input-v1', 'elf_sha256': ELF_SHA256, 'files': files,
            'source_identity': input_identity.capture(Path(__file__).resolve().parents[1], 'name_text')}

def transform(stage, elf, binding=None):
    actual = input_binding(stage.inputs, elf)
    if binding is None:
        binding = actual
    input_identity.require_current(binding)
    if binding != actual: raise ValueError('name generated source binding drift')
    files = stage.inputs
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
             'files':stage.output_hashes(transformed, binding['files'])}
    return stage.publish(transformed, receipt)


instrument = AotProducer('at1-name-instrumentation.json', transform, sidecar='input')

def main():
    result = bound_stage_cli(__doc__, snapshot, instrument)
    if result is not None:
        print(json.dumps({'hooks': result['hooks']}))


if __name__ == '__main__':
    main()
