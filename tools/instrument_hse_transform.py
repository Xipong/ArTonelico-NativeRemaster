"""Bind the original HSE scaling owner and its private clip matrix authors."""
from hashlib import sha256

from instrument_screen_font_units import exact


PRODUCERS = {
    'unit_000B.cpp': (0x12f9c4, 17, '773860366357b3625ee2dd220fd12eb68cf6e0501d10950082fcee3eb7722a4f'),
    'unit_0020.cpp': (0x1806f8, 16, '88b0e769cb073813e52a776ae1da586d2ef5523b16748577c76c7adca9045c13'),
}
FIELD_SETUP = '    set32(c.r[13], c.r[18].w[0] + 208u);'
FIELD_END = '    set32(c.r[15], 0u + 1u);'
FIELD_HASH = '17609bdfe19693b7ad6ef2d78d59e98d32d40dd0e2418e6932a2476655fc16da'
FIELD_ARGS = 'c.r[18].w[0],c.r[18].w[0]+144u,c.r[18].w[0]+336u'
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


def instrument_unit(name,text):
    if name in PRODUCERS:
        entry,context,witness=PRODUCERS[name]
        start=text.index(f'    set32(c.r[13], c.r[{context}].w[0] + 208u);',text.index(f'\nL_{entry:08X}:\n'))
        end=text.index('    set32(c.r[15], 0u + 1u);',start)
        source=text[start:end]
        authenticate(source,witness)
        return text[:start]+text[end:]
    if name in SHARED_PRODUCERS:
        for pc,first,last,witness,args in SHARED_PRODUCERS[name]:
            start=text.index(first,text.index(f'\nL_{pc:08X}:\n'))
            end=text.index(last,start)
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
