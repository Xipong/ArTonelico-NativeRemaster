"""Bind HSE scaling and the original private billboard authors."""
from hashlib import sha256

from instrument_screen_font_units import exact


PRIVATE_PRODUCERS = {
    'unit_000B.cpp': (0x12f99c, 0x12fac4, 0x12f9c4, 0x12faac,
                     '06e9fca7685a5bd208612c4f3564baaf7fb46eb34bdc9afe3e6b745668b3a930',
                     'attached_actor', '    set32(c.r[15], 0u + 1u);'),
    'unit_0020.cpp': (0x180658, 0x1808ac, 0x1806f8, 0x180878,
                     'c2e6e54ff7b8757ac7820e8e5b1abd92b2f977a9a3e9755f34a3be8b9f344d7b',
                     'animation_effect', '    set32(c.r[15], 0u + 1u);'),
}
FIELD_SETUP = '    set32(c.r[13], c.r[18].w[0] + 208u);'
FIELD_END = '    set32(c.r[15], 0u + 1u);'
FIELD_HASH = '17609bdfe19693b7ad6ef2d78d59e98d32d40dd0e2418e6932a2476655fc16da'
FIELD_ARGS = 'c.r[18].w[0],c.r[18].w[0]+144u,c.r[18].w[0]+336u'
FIELD_SPRITE = '4cf2651af152dcdcf89058229eb365287a711b6deff7bedeb3d7cd1af942f89d'
SHARED_PRODUCERS = {
    'unit_002D.cpp': ((0x1b50f0, FIELD_SETUP, FIELD_END, FIELD_HASH, FIELD_ARGS),),
    'unit_002E.cpp': tuple((pc, FIELD_SETUP, FIELD_END, FIELD_HASH, FIELD_ARGS) for pc in (0x1bb448,0x1bb588)),
    'unit_0035.cpp': ((0x1d5b24, '    set32(c.r[12], c.r[21].w[0] + 208u);',
                      '    st32((c.r[21].w[0] + 1156u), 0u);',
                      '4946de550e4e65f3dbcc9ddda220b8128a5afc2e85a84b1fe891c1c0b40599a7',
                      'c.r[21].w[0],c.r[21].w[0]+960u,c.r[21].w[0]+16u'),),
    'unit_0036.cpp': ((0x1db800, '    set32(c.r[14], c.r[4].w[0] + 144u);',
                      '    set32(c.r[15], ld32((c.r[5].w[0] + 180u)));',
                      '627620f04979d562c2e17df5bde050ff7284413ea6b4b6ee1f6d7404af72e060',
                      'c.r[4].w[0],c.r[4].w[0]+144u,c.r[5].w[0]+2000u'),),
}
SCALE_SOURCE = '1aaea2d50bfd9da36d6f06181ff94a8f8fffbbfd6bf17f3f5514408fd81df349'
SCALE_START = '    c.f[0] = ld32((c.r[5].w[0] + 140u));\n'


def authenticate(source, witness):
    if sha256(source.encode('ascii')).hexdigest()!=witness:
        raise ValueError('HSE transform source body drift')


def private_billboard(name,text):
    entry,stop,setup,drawn,witness,source,resume=PRIVATE_PRODUCERS[name]
    begin=text.index(f'L_{entry:08X}:\n')
    end=text.index(f'L_{stop:08X}:\n',begin)
    original=text[begin:end]
    authenticate(original,witness)
    setup_label=f'L_{setup:08X}:\n'
    before,contents=original.split(setup_label)
    identity=before.rsplit('\n',2)[-2]+'\n'
    if 'c.pc = 0x00341F68u' not in identity:
        raise ValueError('HSE billboard identity owner drift')
    before=exact(before,identity,'    c.budget -= 10;\n')
    after=contents[contents.index(resume):]
    draw_call=next(line for line in after.splitlines(keepends=True) if 'c.pc = 0x00127A88u' in line)
    start=f'    ps2::at1_actor_projection::begin_{source}_turn(c);\n'
    after=exact(after,draw_call,start+draw_call)
    drawn_label=f'L_{drawn:08X}:\n'
    after=exact(after,drawn_label,drawn_label+'    ps2::at1_actor_projection::finish_effect_turn(\n'
                f'        c,ps2::at1_actor_projection::BillboardSource::{source});\n')
    return text[:begin]+before+setup_label+after+text[end:]


def field_sprite(text):
    begin=text.index('L_001B5034:\n')
    end=text.index('L_001B52C0:\n',begin)
    original=text[begin:end]
    authenticate(original,FIELD_SPRITE)
    branch=('    { const bool t = c.r[15].d[0] == 0ull; c.r[19].d[0] = c.r[5].d[0] + 0ull;'
            '  if (t) { goto L_001B52A0; } }\n')
    changed=exact(original,branch,branch+
                  '    if (ps2::at1_actor_projection::begin_field_turn(c)) {\n'
                  '        c.budget -= 49;\n'
                  '        goto at1_field_sprite_material;\n'
                  '    }\n')
    material='    set32(c.r[15], 0u + 1u);\n    st32((c.r[18].w[0] + 1156u), c.r[15].w[0]);'
    changed=exact(changed,material,'at1_field_sprite_material:\n'+material)
    changed=exact(changed,'L_001B5294:\n','L_001B5294:\n'
                  '    if (ps2::at1_actor_projection::finish_field_turn(c)) {\n'
                  '        c.budget -= 6;\n'
                  '        goto L_001B52A0;\n'
                  '    }\n')
    return text[:begin]+changed+text[end:]


def instrument_unit(name,text):
    if name in PRIVATE_PRODUCERS:
        return '#include "at1_actor_projection.hpp"\n'+private_billboard(name,text)
    if name in SHARED_PRODUCERS:
        if name=='unit_002D.cpp':
            text=field_sprite(text)
        for pc,first,last,witness,args in SHARED_PRODUCERS[name]:
            start=text.index(first,text.index(f'\nL_{pc:08X}:\n'))
            end=text.index('at1_field_sprite_material:\n'+last if name=='unit_002D.cpp' else last,start)
            authenticate(text[start:end],witness)
            text=text[:start]+f'    ps2::at1_actor_projection::publish_shared_basis(c,{args});\n'+text[end:]
        return '#include "at1_actor_projection.hpp"\n'+text
    if name=='unit_0009.cpp':
        start=text.index(SCALE_START,text.index('\nL_00127ABC:\n'))
        end=text.index('L_00127BE8:\n',start)
        source=text[start:end]
        authenticate(source,SCALE_SOURCE)
        replacement=('    c.r[20].d[0] = c.r[5].d[0];\n'
                     '    ps2::at1_actor_projection::begin(c);\n'
                     '    goto L_00127BE8;\n'
                     'L_00127B4C:\n'
                     '    throw std::runtime_error("Retired HSE matrix builder continuation");\n')
        return '#include "at1_actor_projection.hpp"\n'+exact(text,source,replacement)
    if name=='unit_000A.cpp':
        anchor='\nL_00128760:\n    c.r[16].d[0] = ld64((c.r[29].w[0] + 224u));'
        return exact(text,anchor,anchor.replace('    c.r[16]','    ps2::at1_actor_projection::finish(c);\n    c.r[16]'))
    return text
