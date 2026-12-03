"""Bind native field rooms and environment to their retail authors."""

import re

from instrument_scene_units import block, sha

OWNER = 'ps2::at1_field_rooms::'
ROOMS = OWNER + 'rooms'

SPANS = {
    'unit_002B.cpp':(
        (0x1aed8c,0x1aedb8,'0acd2966249489725e92bf1dd3210f39641735b9e59d381aad926bf46fb4f5c3',
         'a0699465dc4fccdd63b8c502814a170bcaec20390632b2c8650d9b8994a0f2c4'),
        (0x1afba8,0x1afc28,'1ef42b1e6ba47eaa1f0b1bfb2cef47bb6d1ae547794423fde4af048c3a5cec41',
         'af1c96146bb6eab572c670004fd1213f564778b86fd2efc9dbce905e523e1958'),
        (0x1afc28,0x1afc98,'57329825f85356c4d4760235a9413ae68230a2b17433d5e9a63b1afa12f4f82d',
         '92e9d546553cebce9ac498f1f0ba6cd4e5a0c1f16073867de6669c24c71ab76b'),
        (0x1afc98,0x1afcf0,'3826a24407cb272c08907511560a4197391fc438c3a94105df4a3b648893a428',
         '88768000d25184f80e0370fc0214d449836c2035eef66ff212d271c0f65559ec'),
        (0x1afd74,0x1afdcc,'1c3674026de840494d1a9663e0dafbc01fc1e00fe9c3c2b55ce34a4939c49630',
         'e5bf5b6c510803aeb12e964614dcfb52d0b6786231f3157ae81fdd007faf92a9'),
    ),
    'unit_002C.cpp':(
        (0x1b03ac,0x1b03d4,'f5418d5e7579373bdd1e065e9e981a170ff43a2c6adc03b5f77e4e00b9f717a3',
         'c02a5fddea9fd6e1cf8111d67bc2a0081b02dffdf1e6d34703237c2dc92be309'),
        (0x1b04cc,0x1b0768,'f42e27b419babfda46bfc87f2ae2f4edbd88104e4fcc595e25f5b5cf7859b3bb',
         '3ad67d2272a6d6ea4d83e26e6833f34753ea4d3cf4b66e43ec254423ef75db67'),
    ),
    'unit_002E.cpp':(
        (0x1b8918,0x1b8a80,'7f820b00f3083da2c71ea9768c884c76398073df9c98622478147776e8cd369a',
         'b684cfd34ab2c225b3fd3b2ea25d1b9966e90d478375d8cc633e8653eff6bbc4'),
    ),
    'unit_0018.cpp':(
        (0x160e18,0x160f0c,'a99030eea00c40540c20de9c85e8a92531d065b292c98253bb4c04f3075da867',
         'bbfe65c32c2656a6df91fee1986a4b6980ceced569f89847fc4481528e4c3e84'),
    ),
    'unit_0033.cpp':(
        (0x1ce43c,0x1ce454,'5726b1787ae410523de23aeec2330c39f826b246608173f7e285af7945d0923d',
         'd4b17ebfbc93217199ef50ef72f0ff0cd52707388abf27e478bfde598579bf88'),
    ),
    'unit_0037.cpp':(
        (0x1dc27c,0x1dc338,'79ea6eccd7eac757d8a96bb3ded8ad3b3367e62001dd827bf05b55123e1de055',
         '63b131efa5fb9c615d375eae624b66b10a56c1c3559c893c35c08b6593a76be7'),
        (0x1dcc88,0x1dccbc,'6ab5d051f7c1f2774afc6af0a1809cfd935e96582517f8c6b6c39811d789e544',
         '90b2fdd46ff23a07bf9108586f9130da0e1453170f4eeecbb5fce51246a3d5f9'),
        (0x1dd90c,0x1ddb68,'f76523ba88c5bd7f5e82494742064fbd16f2ccf74a8fe2f50295e81bb51f954c',
         'b17dca31eac13c16715aeebeea14c2896e29a1960e264e19be9a91eb381b8eda'),
    ),
}

STAGE_MATERIAL_SPANS = (
    (0x159e0c,0x159fb4,'59e9645832aec58ed9db5cfcaa5dac636c2e92c27e4b32057d1af5e76f9c1b9f',
     'e08841fef7e5b8144a07dd5e555a2065fe8a1eb0703ec0e768a8081b1fbd9062'),
    (0x15b480,0x15b640,'efe699bae39f3397a1d1699793d0d185d9feed204353ae9a5726afb3a5a8aae1',
     'bc7497fcadd844098af5f4fc0d9d6b20920d70284b135f5fbdc5290df3c11294'),
    (0x15bb44,0x15bb90,'aabc43f3ab4cfa63a3f52cb19a578b6c3c0a687b4b47d8d11d9900df2dfe8e26',
     'cf76cf2ebc0b83f7ecfeaae4e590cd4dffd7367c0fee9e4e3a431667a44bde58'),
)

ROOM_MATERIAL_SPANS = (
    ('unit_0017.cpp',0x15f840,0x15f8a0,'1c2d4be032d41eabf8479862622b8061309b4f62a0961fc81432118445a0961a',
     'f234592a5e64309c33c5618794a9a750fbd89794ffc6099f9a1e59769506bef1'),
    ('unit_0018.cpp',0x160ccc,0x160d38,'cd45929cb03000cd085c93c76c493757da4fc224e14b2c32446f2778e6827058',
     'a54978bdb1fc8e64a50c737ab301a528d97a985b438b0e37515b8cd019bd9a83'),
    ('unit_0018.cpp',0x160d38,0x160e18,'55aadc825a96e438a1c326173b89b6599bbbca9d7f01e85fd80a36da67a99a32',
     '06caa6d9b51e83b0dbb21773b8327c4d0e99c5f3a2ff476e429a2521bc701317'),
    ('unit_0005.cpp',0x1164b8,0x116510,'17add8cdb7abdfe2777bd770de8b2572fb7edf6416edab5e90dac05333bc1d4f',
     '9e66ef6d00f959f3185f670e59cfe71ddee25f1187694d433fc37449aafd7a3d'),
    ('unit_0003.cpp',0x10ecdc,0x10ed04,'8d41ab5ce309031b069a9e27307d19ecbb29a12cffca6b9767fac0d5bc7c029d',
     '36b52517ec7eb74636a53b45c613a68e39944046a7bc649a762e1e202a4459ee'),
)


def verify(source, owner, image):
    for lo, hi, aot, elf in SPANS[owner]:
        if (sha(block(source, lo, hi).encode()) != aot or
                (image is not None and sha(image.read(lo, hi-lo)) != elf)):
            raise ValueError(f'field room source drift at {lo:#x}')


def verify_stage_material(source,image):
    for lo,hi,aot,elf in STAGE_MATERIAL_SPANS:
        if sha(block(source,lo,hi).encode())!=aot or sha(image.read(lo,hi-lo))!=elf:
            raise ValueError(f'stage material source drift at {lo:#x}')
    for address in (0x992a9c,0x992aa0):
        if image.u32(address)!=0x159f38:
            raise ValueError('stage Type 50/51 clamp author drift')

def verify_room_material(files, image):
    for owner,lo,hi,aot,elf in ROOM_MATERIAL_SPANS:
        if sha(block(files[owner].decode(),lo,hi).encode())!=aot or sha(image.read(lo,hi-lo))!=elf:
            raise ValueError(f'field material source drift at {lo:#x}')
    for address,value in ((0x992f84,0x160ccc),(0x992f88,0x160ccc),(0x94b1e4,0x44),(0x94b1ec,0x48)):
        if image.u32(address)!=value:
            raise ValueError(f'field material table drift at {address:#x}')


def replace_once(source, old, new):
    if source.count(old) != 1:
        raise ValueError('field room instruction binding changed')
    return source.replace(old, new, 1)


def replace_body(source, lo, hi, new):
    old = block(source, lo, hi)
    old_labels = set(re.findall(r'^L_[0-9A-F]{8}(?=:)', old, re.M))
    live_labels = set(re.findall(r'^L_[0-9A-F]{8}(?=:)', new, re.M))
    source = replace_once(source, old, new)
    for retired in old_labels-live_labels:
        source = re.sub(rf'^    case \d+u: goto {retired};\n', '', source, flags=re.M)
        if re.search(rf'\bgoto {retired};', source):
            raise ValueError(f'field room continuation remains reachable at {retired}')
    return source


def instrument_lifetime(source):
    source = replace_body(source, 0x1aed8c, 0x1aedb8,
        f'L_001AED8C:\n    {ROOMS}.clear();\n'
        '    c.r[14].d[0] = 0ull;\n'
        '    set32(c.r[13], 0xD11E20u);\n'
        '    c.r[15].d[0] = 0ull;\n'
        '    c.budget -= 4;\n')
    old = block(source, 0x1afba8, 0x1afc28)
    prologue = old[:old.index('    c.r[14].d[0] = 0ull')]
    allocation = old[old.index('    { c.r[31].sd[0] = static_cast<std::int32_t>(0x001AFBECu)'):
                     old.index('L_001AFC04:')]
    return_code = old[old.index('L_001AFC14:'):]
    allocation = replace_once(allocation,
        'st32((c.r[16].w[0] + 8u), c.r[2].w[0]);',
        'c.r[16].d[0] = c.r[2].d[0];')
    allocation = replace_once(allocation,
        '    { const bool t = 0ull == 0ull; set32(c.r[2], ld32((c.r[16].w[0] + 8u)));  if (t) { goto L_001AFC14; } }\n',
        f'    {ROOMS}.publish(c.r[16].w[0]);\n'
        '    c.r[2].d[0] = c.r[16].d[0];\n'
        '    goto L_001AFC14;\n')
    native = (prologue +
        f'    if ({ROOMS}.size()=={OWNER}Rooms::max_rooms) {{\n'
        '        c.r[2].d[0] = 0ull;\n'
        '        goto L_001AFC14;\n'
        '    }\n'
        '    set32(c.r[4], 16u);\n'
        '    c.budget -= 8;\n' +
        allocation + return_code)
    source = replace_body(source, 0x1afba8, 0x1afc28, native)

    old = block(source, 0x1afc28, 0x1afc98)
    new = replace_once(old,
        '    set32(c.r[15], c.r[17].w[0] << 2);\n'
        '    set32(c.r[15], c.r[15].w[0] + c.r[18].w[0]);\n'
        '    set32(c.r[16], c.r[15].w[0] + 112u);\n'
        '    set32(c.r[4], ld32((c.r[16].w[0] + 8u)));',
        f'    set32(c.r[16], {ROOMS}.address(c.r[17].w[0]));\n'
        '    c.r[4].d[0] = c.r[16].d[0];')
    new = replace_once(new, 'set32(c.r[4], ld32((c.r[16].w[0] + 8u)));',
                       'c.r[4].d[0] = c.r[16].d[0];')
    new = replace_once(new, '    c.budget -= 2;\n    { c.r[31].sd[0] = static_cast<std::int32_t>(0x001AFC68u);',
                       f'    {ROOMS}.retire(c.r[17].w[0]);\n'
                       '    c.budget -= 2;\n    { c.r[31].sd[0] = static_cast<std::int32_t>(0x001AFC68u);')
    new = replace_once(new, 'c.r[15].d[0] = c.r[17].sd[0] < 2048ll ? 1ull : 0ull;',
                       f'c.r[15].d[0] = c.r[17].w[0] < {ROOMS}.size();')
    new = replace_once(new, 'st32((c.r[16].w[0] + 8u), 0u);', '')
    new = replace_once(new, 'L_001AFC84:\n', f'L_001AFC84:\n    {ROOMS}.clear();\n')
    source = replace_once(source, old, new)

    # The former per-room service hook 1B8910 was empty.
    source = replace_body(source, 0x1afc98, 0x1afcf0,
        'L_001AFC98:\n    c.budget -= 2;\n    c.pc = c.r[31].w[0];\n    return;\n')

    old = block(source, 0x1afd74, 0x1afdcc)
    return replace_once(source, old, replace_once(old,
        'set32(c.r[16], ld32((c.r[15].w[0] + 120u)));',
        f'set32(c.r[16], {ROOMS}.address(c.r[17].w[0]));'))


def instrument_events(source):
    old = block(source, 0x1b03ac, 0x1b03d4)
    call = old[old.index('    c.budget -= 2;\n    { c.r[31].sd[0]'):]
    new = (
        'L_001B03AC:\n'
        f'    switch ({OWNER}select_ordered_room(c)) {{\n'
        f'    case {OWNER}OrderedRoom::end:\n'
        '        c.r[16].d[0] = ld64(c.r[29].w[0]);\n'
        '        goto L_001B03E4;\n'
        f'    case {OWNER}OrderedRoom::skip: goto L_001B03D4;\n'
        f'    case {OWNER}OrderedRoom::candidate: break;\n'
        '    }\n' + call)
    source = replace_once(source, old, new)
    return replace_body(source, 0x1b04cc, 0x1b0768,
        f'L_001B04CC:\n    {ROOMS}.set_active(c.r[4].sd[0],std::nullopt,(c.r[5].w[0]&1u)!=0);\n'
        '    c.budget -= 9;\n    c.pc = c.r[31].w[0];\n    return;\n'
        f'L_001B0528:\n    {ROOMS}.set_active(c.r[4].sd[0],c.r[5].sd[0],(c.r[6].w[0]&1u)!=0);\n'
        '    c.budget -= 9;\n    c.pc = c.r[31].w[0];\n    return;\n'
        f'L_001B0590:\n    {ROOMS}.approach(c);\n    return;\n')


def instrument_depth(source):
    old = block(source, 0x1b8918, 0x1b8a80)
    body = '    set32(c.r[15], ld32((c.r[4].w[0] + 40u)));\n    c.r[15].d[0] = c.r[15].d[0] & 256ull;'
    if old.count(body) != 2:
        raise ValueError('field room depth admission drift')
    new = old.replace(body, f'    set32(c.r[15], {OWNER}visible_to_source(c.r[4].w[0]) ? 256u : 0u);')
    return replace_once(source, old, new)


def instrument_rejection(source):
    for lo, hi, depth in ((0x160e18,0x160e74,'true'), (0x160e74,0x160f0c,'false')):
        body = block(source, lo, hi)
        new = replace_once(body, 'set32(c.r[16], ld32((c.r[5].w[0] + 12u)));',
            f'set32(c.r[16], {ROOMS}.first_rejected(c.r[5].w[0],{depth},c.r[4].w[0]));')
        new = new.replace('set32(c.r[16], c.r[16].w[0] + 48u);',
                          f'set32(c.r[16], {ROOMS}.next_rejected(c.r[16].w[0]));')
        label = 'L_00160E3C:\n' if depth == 'true' else 'L_00160EA0:\n'
        advance = '        goto L_00160E50;\n' if depth == 'true' else (
            f'        set32(c.r[16], {ROOMS}.next_rejected(c.r[16].w[0]));\n'
            '        goto L_00160EE8;\n')
        new = replace_once(new, label, label +
            '    if (ps2::at1_qmap_material::apply_hidden('
            f'c,c.r[17].w[0],c.r[16].w[0],{depth})) {{\n'
            + advance + '    }\n')
        source = replace_once(source, body, new)
    return source


def instrument_stage(source, owner):
    stage = 'ps2::at1_scene_lists::stage_environment::'
    registry = stage + 'stage_lists'
    if owner == 'unit_0037.cpp':
        for pc,call in ((0x1dc27c,f'{registry}.retire(c.r[4].w[0]);'),
                        (0x1dcc88,f'{registry}.publish(c.r[22].w[0]);')):
            label=f'L_{pc:08X}:\n'
            source=replace_once(source,label,label+f'    {call}\n')
        body=block(source,0x1dd90c,0x1ddb68)
        next_layer=body.index('L_001DD95C:\n')+len('L_001DD95C:\n')
        switch_end=body.index('    set32(c.r[14], ld32((c.r[29].w[0] + 16u)));',next_layer)
        native=(body[:next_layer]+f'    c.f[1] = {stage}depth_switch(c.r[17].w[0],c.r[16].w[0]);\n'+
                body[switch_end:])
        for source_reg in (15,20):
            native=replace_once(native,f'set32(c.r[15], ld32((c.r[{source_reg}].w[0] + 25760u)));',
                f'set32(c.r[15], {stage}layer_count(c.r[17].w[0]));')
        source=replace_once(source,body,native)
    else:
        label='L_001CE43C:\n'
        source=replace_once(source,label,label+
            f'    {registry}.retire(ld32(c.r[16].w[0]+15824u)+2480u);\n')
    return '#include "at1_scene_lists.hpp"\n'+source


def instrument(source, owner, image=None, verify_text=True):
    if verify_text:
        verify(source, owner, image)
    if owner in ('unit_0033.cpp','unit_0037.cpp'):
        return instrument_stage(source,owner)
    transform = {'unit_002B.cpp':instrument_lifetime, 'unit_002C.cpp':instrument_events,
                 'unit_002E.cpp':instrument_depth, 'unit_0018.cpp':instrument_rejection}[owner]
    header = 'at1_qmap_material.hpp' if owner == 'unit_0018.cpp' else 'at1_field_rooms.hpp'
    return f'#include "{header}"\n' + transform(source)
