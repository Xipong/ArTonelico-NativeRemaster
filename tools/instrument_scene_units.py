"""Source lifetime around the Qmap field walk and dynamic local roster dispatch."""
from aot_stage import sha, source_block as block

QMAP_FIELD_OWNER = 'unit_002C.cpp'
QMAP_FIELD_ROSTER = (0x1b0088,0x1b02fc,
    '2da2aec6da3bacdbc989657cbb9ab1683f0d991f2f9ae14a03772fc3b2c3a333',
    '94aea0140dea65dac3ca0b319ef375bac0149a13b848e24fbd5224e37bb98abd')

QMAP_FIELD_BASIS = (0x1b0218,0x1b02d8,
    '9dae7b3365de80f7a899a837cbd4f030980dd69a7cbdd101982de186858cd13b',
    'f8560db41f5a36774f013ddec3da83fced822aa9fb9f11da3525d0301d78b3e3')

FIELD_REGISTRY_MEMBER = (0x1b0090,0x1b00c4,
    '5b1bcdd49b6a0d2c841add20ad63324a4df6fe76cacb7720a6b4cc78bd2869a5',
    'efe805273d6208295ea906b5594e933a0296909c4508395d1f26a4456346e046')
FIELD_REGISTRY_BOUNDS = (0x1b0138,0x1b0194,
    '204ecedde59ec0b2a9e1911bbd167718168a1fe42574180a7b7455fdf9fdbc1d',
    '574624109366bb024e116be614481d722e0a86a91436cfeffb6d1e6719b95635')


QMAP_FIELD_PROJECTION = (0x1afe60,0x1afeb0,246,
    '8ef01d3fd839cfccb6c9af16c6007f15f485107b2adac0d0c6007d2a1d0c5691',
    '2fcaeeb6d39f6ec10ac33d488c3f7924500e6884092f738d91d3bb6c60d57e01')
QMAP_FIELD_PROJECTION_CALL = (0x1b00f4,0x1b0104,
    'dd6df61a87fafbf74eb2a6928f540b7fcc389b14b8edb0b3a3972e23661c37fe',
    'f12751ae19a81f9d1a0c9dcaecc52490895e4b854482008fb2460307720f5b1f')


def validate_qmap_field_projection(source,image):
    first,last,entry,aot,elf=QMAP_FIELD_PROJECTION
    if (sha(image.read(first, last - first)) != elf or source.count(f'case {entry}u: goto L_{first:08X};') != 1):
        raise ValueError('Qmap field anchor projector source drift')


def instrument_qmap_field_basis(source,image=None):
    original=source
    first,last,aot,elf=QMAP_FIELD_ROSTER
    roster=block(source,first,last)
    if image is not None and sha(image.read(first, last - first)) != elf:
        raise ValueError('Qmap field registry continuations drift')
    lo,hi,aot,elf=QMAP_FIELD_PROJECTION_CALL
    projection=block(original,lo,hi)
    if image is not None and sha(image.read(lo, hi - lo)) != elf:
        raise ValueError('Qmap field anchor projector call drift')
    projector='ps2::at1_qmap_atlas::field_registry_projection'
    raw='if (depth < kMaxDepth) unit_002B(c, 246u, depth + 1u);'
    if projection.count(raw)!=1:raise ValueError('Qmap field anchor projector dispatch drift')
    selected=(f'if (depth < kMaxDepth) {{ '
              f'if ({projector}.active()) {projector}.project<unit_002B>(c,depth+1u); '
              f'else unit_002B(c, 246u, depth + 1u); }}')
    projected=roster.replace(projection,projection.replace(raw,selected,1),1)
    finish='ps2::at1_qmap_atlas::finish_qmap_run();'
    stop=projector+'.end(); '+finish
    bounded=(projected.replace('return;', '{ '+stop+' return; }')
                      .replace('preempt(c)', 'ps2::at1_qmap_atlas::preempt_field_scene(c)')
                      .replace('L_001B0194:\n', 'L_001B0194:\n    '+finish+'\n',1)
                      .replace('L_001B0088:\n', f'L_001B0088:\n    {projector}.begin(c);\n',1))
    source=source.replace(roster,bounded,1)
    exit_label='L_001B02FC:\n'
    if source.count(exit_label)!=1:raise ValueError('Qmap field registry exit drift')
    source=source.replace(exit_label,exit_label+'    '+stop+'\n',1)

    lo,hi,aot,elf=QMAP_FIELD_BASIS
    body=block(source,lo,hi)
    if image is not None and sha(image.read(lo, hi - lo)) != elf:
        raise ValueError('Qmap field-scene complete basis drift')
    call='    { c.r[31].sd[0] = static_cast<std::int32_t>(0x001B02D8u);'
    if body.count(call)!=1:raise ValueError('Qmap field-scene dispatch drift')
    owned=('L_001B0218:\n'
           '    if (!ps2::at1_qmap_atlas::route_field_scene_item<unit_0017>(c,depth)) '
           f'{{ {projector}.end(); return; }}\n')
    source = source.replace(body,owned,1)
    for pc in (0x1b01ec,0x1b02d8):
        label=f'L_{pc:08X}:\n'
        start=source.index(label)+len(label)
        read='set32(c.r[15], ld32((c.r[16].w[0])));'
        first=source.index(read,start)
        if source.find('\nL_',start,first)!=-1:
            raise ValueError('Qmap field roster cursor drift')
        source=source[:first]+source[first:].replace(
            read,'set32(c.r[15], ps2::at1_qmap_atlas::field_room_has_placement(c));',1)
    member, bounds = (block(source,lo,hi) for lo,hi,_,_ in (FIELD_REGISTRY_MEMBER, FIELD_REGISTRY_BOUNDS))
    for body,(lo,hi,aot,elf) in ((member, FIELD_REGISTRY_MEMBER), (bounds, FIELD_REGISTRY_BOUNDS)):
        if image is not None and sha(image.read(lo, hi - lo)) != elf:
            raise ValueError('Qmap field registry body drift')
    for entry,at in ((11,0x1b0090),(12,0x1b0094),(21,0x1b0138)):
        if source.count(f'case {entry}u: goto L_{at:08X};')!=1:
            raise ValueError('Qmap field registry entry drift')
    native_member = ''
    for pc,begin in ((0x1b0090,'true'),(0x1b0094,'false')):
        native_member += (f'L_{pc:08X}:\n'
            f'    switch (ps2::at1_qmap_atlas::select_field_registry_member<{begin}>(c)) {{\n'
            '    case ps2::at1_qmap_atlas::RegistryMember::end: goto L_001B02FC;\n'
            '    case ps2::at1_qmap_atlas::RegistryMember::skip: goto L_001B02EC;\n'
            '    case ps2::at1_qmap_atlas::RegistryMember::candidate: goto L_001B00C4;\n'
            '    }\n')
    source = source.replace(member,native_member,1)
    source = source.replace(bounds,'L_001B0138:\n'
        '    if (ps2::at1_qmap_atlas::select_field_registry_bounds(c)) goto L_001B01A4;\n',1)
    return '#include "at1_qmap_atlas.hpp"\n'+source


QMAP_OWNER = 'unit_0017.cpp'
QMAP_SPANS = (
    (0x15c000, 0x15c33c, 1, '8918ea41c7bbbb27752aeacd0c6f7b23c342aceb50ee4798e95ab74dedb7ab24',
     '13528b89f6f8e77fb947ec77bea1616145d654f3b8d507c373ed9a3ecb47c63c'),
    (0x15c33c, 0x15cad0, 15, '733d8145fe9f51f201159f4f8b696367d8a60c5824761b8756f15ff17b43c633',
     '5600c4a4a4c9d9728bd3edb650d80204e3c7dd1fd917e717e61fba66f1e7bfa5'),
    (0x15cad0, 0x15d184, 29, '5718f1d4aacf3be708bdf50b1ef268555018bff26cfd324eff50d5b2f6e000ef',
     '5a686704d8c24d4c719cce365df46c8edc68d70730451db9f664580e9b3addb0'),
    (0x15d184, 0x15d848, 42, '1a628cb6aec0974ed9f4054825caae6325ad6a14b5fd8a8c4841ba8feaf899e8',
     '95d36fd1cb710a8c4039e2ce0cb7bdaf55754905e69005559106b290b1ea903e'),
    (0x15d848, 0x15e034, 56, '79d1092d5f6f3ecd3cf00938106abb4e484dd6d2f99854a91dc1b65e3ebf623d',
     'b644e2f1856fe811d62788d2641b60424d14889335eec2366f6c74e0a609da9a'),
    (0x15f5c4, 0x15f63c, 126, 'dd276c7ec3ee767a2cec25854660a863639919f834c6f3cb0b4139b22c770a4b',
     '184752b2bd152e96848935fc12919cdc4146326823785ac3f40132856711bf2b'),
    (0x15f63c, 0x15f730, 127, '13ab4a38b1474785360c381dea22847d1c630c2ab224e8dc1b3a9d832e02569a',
     '472396939e543258d0c87f22d338538b39c12a459f540f7559265a9698c1aea9'),
    (0x15f730, 0x15f840, 132, '664288cb1b57fcfc274a48c4f86ac051078c928fd4f45c7e6adcecb037aa8837',
     'c905d67b4196273169b3568fe1aa4d6c6fbd3148b673afb368ff7ce5f4680e26'),
)


def instrument_qmap_atlas(source, image=None):
    if 'at1_qmap_atlas' in source:
        raise ValueError('already Qmap atlas instrumented')
    for lo, hi, entry, aot, elf in QMAP_SPANS:
        if (image is not None and sha(image.read(lo, hi - lo)) != elf or source.count(f'case {entry}u: goto L_{lo:08X};') != 1):
            raise ValueError(f'Qmap atlas AOT/ELF drift at {lo:08X}')
    # This is the live local-list (non-perspective) candidate rectangle.
    # Its callers, depth handling and their resume points remain unchanged.
    local_bounds = block(source, 0x15f5c4, 0x15f63c)
    source = source.replace(local_bounds, 'L_0015F5C4:\n'
        '    ps2::at1_qmap_atlas::test_local_list_bounds(c);\n'
        '    return;\n', 1)
    local_roster = block(source, 0x15f63c, 0x15f730)
    local_replacement = ''
    for entry, pc in enumerate((0x15f63c, 0x15f6dc, 0x15f6f0, 0x15f704, 0x15f710), 127):
        label=f'L_{pc:08X}:'
        if local_roster.count(label+'\n') != 1 or source.count(f'case {entry}u: goto {label[:-1]};') != 1:
            raise ValueError('Qmap local roster continuation drift')
        local_replacement += (f'{label}\n'
            f'    ps2::at1_qmap_atlas::route_local_list<unit_0017>(c, 0x{pc:08X}u, depth);\n'
            '    return;\n')
    source = source.replace(local_roster, local_replacement, 1)
    # Keep the original Qmap dispatch and return PC after replacing its actual matrix producer.
    basis = block(source, 0x15f428, 0x15f4f4)
    call = '    { c.r[31].sd[0] = static_cast<std::int32_t>(0x0015F4F4u);'
    if basis.count(call) != 1:
        raise ValueError('Qmap field-record dispatch drift')
    source = source.replace(basis, 'L_0015F428:\n'
                            '    ps2::at1_qmap_atlas::prepare_field_record_basis<false>(c);\n'
                            + basis[basis.index(call):], 1)
    # The five source owners retain their material/game callbacks and actual
    # continuation PCs. Retire all CPU vertex projection, culling and packet
    # authoring bodies; original and sampled frames share the same resource.
    import re
    for kind,lo,hi in ((0,0x15c000,0x15c33c),(1,0x15c33c,0x15cad0),
                       (2,0x15cad0,0x15d184),(4,0x15d184,0x15d848),
                       (3,0x15d848,0x15e034)):
        original=block(source,lo,hi)
        owned=''.join(f'L_{pc}:\n'
            f'    ps2::at1_qmap_atlas::render_world<{kind}>(c, 0x{pc}u, depth);\n'
            '    return;\n' for pc in re.findall(r'^L_([0-9A-F]{8}):$',original,re.MULTILINE))
        source=source.replace(original,owned,1)
    # Replace the complete pinned per-item owner. Keep each authentic
    # resume entry and the exact tail-dispatch policy for the live kind table.
    roster = block(source, 0x15f730, 0x15f840)
    entries = (0x15f730, 0x15f758, 0x15f764, 0x15f790, 0x15f79c, 0x15f7a4, 0x15f7b0,
               0x15f7b8, 0x15f7c4, 0x15f7cc, 0x15f7d8, 0x15f7e0, 0x15f7ec, 0x15f82c)
    replacement = ''
    for i, pc in enumerate(entries):
        label = f'L_{pc:08X}:'
        if roster.count(label) != 1 or source.count(f'case {132+i}u: goto {label[:-1]};') != 1:
            raise ValueError('Qmap regular item continuation drift')
        replacement += (f'{label}\n'
            f'    if (ps2::at1_qmap_atlas::route_item<unit_0016,unit_0017,unit_0005>(c, 0x{pc:08X}u, depth))\n'
            '        goto AT1_QMAP_KIND_DISPATCH;\n'
            '    return;\n')
    replacement += ('AT1_QMAP_KIND_DISPATCH:\n'
        '    if (c.pc - 0x0015C000u < 16384u) {\n'
        '        entry = entries_0017[(c.pc - 0x0015C000u) >> 2];\n'
        '        if (entry) goto dispatch_entry;\n'
        '    }\n'
        '    [[clang::musttail]] return dispatch(c, 0u, depth);\n')
    source = source.replace(roster, replacement, 1)
    return '#include "at1_qmap_atlas.hpp"\n' + source
