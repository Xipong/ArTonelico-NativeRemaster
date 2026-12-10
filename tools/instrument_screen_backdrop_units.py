"""Finish the native backdrop owner after its source observers authenticate.

CPU backing allocation, loading, selection, alpha and geometry remain authored.
Image policy and RGB compaction replace the retired residency/transport leaves.
"""
from __future__ import annotations
from aot_stage import require_retail_elf as validate_elf
from aot_stage import replace_once as exact, retired_labels, source_block as block


SPANS = {
    'unit_000C.cpp': (
        (0x133b5c,0x133bf8),
        (0x133bf8,0x133c58),
        (0x133c58,0x133cc8),
        (0x133e94,None),
    ),
    'unit_000D.cpp': (
        (0x134000,0x134040),
        (0x134304,0x134380),
        (0x134590,0x1348d0),
        (0x134c34,0x134cd0),
        (0x13520c,0x135474),
    ),
    'unit_0004.cpp': (
        (0x111880,0x111900),
    ),
}
NS='ps2::at1_backdrop_source'


def retired(old,keep=()):
    return retired_labels(old, keep, "throw std::runtime_error(\"Retired backdrop transport continuation\");")


def replace(text,first,last,new,keep=()):
    old=block(text,first,last)
    return exact(text,old,new+retired(old,keep))


def instrument_unit(name,text,elf):
    if name not in SPANS:return text
    validate_elf(elf)
    for first,last in SPANS[name]:
        block(text,first,last)
    if name=='unit_0004.cpp':
        # A published backdrop band owns descriptor 1 directly. It has no
        # guest allocation for the generic image-residency calls to touch.
        text=exact(text,'L_00111880:\n','L_00111880:\n'
            f'    if (c.r[5].w[0]==1u) {{{NS}::require_source();\n'
            '        c.r[16].d[0]=c.r[4].d[0];goto L_00111900;}\n')
    elif name=='unit_000C.cpp':
        text=replace(text,0x133b5c,0x133bf8,'')
        call=next(line for line in block(text,0x133bf8,0x133c58).splitlines(True) if '0x00133B5Cu' in line)
        text=exact(text,call,f'    c.r[31].sd[0]=0x00133C40;{NS}::initialize(c);\n    goto L_00133C48;\n')
        text=replace(text,0x133c40,0x133c48,'')
        call=next(line for line in block(text,0x133c58,0x133cc8).splitlines(True) if '0x00133BBCu' in line)
        text=exact(text,call,'    st32(c.r[13].w[0]+4u,c.r[15].w[0]);\n')
        old=block(text,0x133c7c,0x133cac)
        a=old.index('    c.r[15].sd[0] = static_cast<std::int32_t>(0x00AE0000u);')
        new=old[:a]+f'    {NS}::release(c);\n    goto L_00133CAC;\n'+retired(old,(0x133c7c,))
        text=exact(text,old,new)
        text=replace(text,0x133e94,None,
            f'L_00133E94:\n    {NS}::initialize(c);return;\n',(0x133e94,))
    else:
        text=replace(text,0x134000,0x134040,'')
        text=replace(text,0x134304,0x134380,
            f'L_00134304:\n    {NS}::pack_rgb(c);return;\n',(0x134304,))
        text=replace(text,0x13520c,0x135474,'')
        text=replace(text,0x134590,0x1345e8,
            'L_00134590:\n    set32(c.r[29],c.r[29].w[0]-16u);\n'
            '    st64(c.r[29].w[0],c.r[16].d[0]);st64(c.r[29].w[0]+8,c.r[31].d[0]);\n'
            f'    c.r[16].d[0]=c.r[4].d[0];{NS}::publish_surface(c);\n'
            '    c.r[16].d[0]=ld64(c.r[29].w[0]);c.r[31].d[0]=ld64(c.r[29].w[0]+8);\n'
            '    set32(c.r[29],c.r[29].w[0]+16u);c.budget-=10;c.pc=c.r[31].w[0];return;\n',(0x134590,))
        for first,last,call in (
            (0x1346d4,0x1346f4,'publish_band(c,c.r[19].w[0],true,depth<kMaxDepth)'),
            (0x134724,0x134754,'publish_band(c,c.r[19].w[0],false,depth<kMaxDepth)'),
            (0x134838,0x134854,'publish_band(c,c.r[16].w[0],false,depth<kMaxDepth)'),
        ):
            text=replace(text,first,last,
                f'L_{first:08X}:\n    {NS}::{call};\n    goto L_{last:08X};\n',(first,))
        for first,last in ((0x1346f4,0x1346fc),(0x134754,0x13475c),
                           (0x134854,0x13485c),(0x134788,0x134790),(0x134888,0x134890)):
            text=replace(text,first,last,f'L_{first:08X}:\n    goto L_{last:08X};\n',(first,))
        paint=block(text,0x1345e8,0x1348d0)
        # These registers formerly named IMAGE chains, never sprite operands.
        for statement in (
            'c.r[23].sd[0] = static_cast<std::int32_t>(0x00590000u);',
            'c.r[22].sd[0] = static_cast<std::int32_t>(0x00030000u);',
            'c.r[22].d[0] = c.r[22].d[0] | 18944ull;',
            'c.r[30].sd[0] = static_cast<std::int32_t>(0x00590000u);',
            'set32(c.r[23], 0u + 7936u);',
            'c.r[19].sd[0] = static_cast<std::int32_t>(0x00040000u);',
            'c.r[19].d[0] = c.r[19].d[0] | 64512ull;',
        ):
            if statement not in paint:raise ValueError('native backdrop chain preamble drift')
            paint=paint.replace(statement,'')
        text=exact(text,block(text,0x1345e8,0x1348d0),paint)
        old=block(text,0x134c34,0x134cd0)
        a=old.index('    set32(c.r[15], ld32((c.r[4].w[0] + 48u)));')
        b=old.index('L_00134C8C:\n')
        obsolete=old[a:b]
        text=exact(text,old,old[:a]+'    c.r[15].sd[0]=0x00c40000;\n    goto L_00134C8C;\n'+
            retired(obsolete)+old[b:])
    return '#include "at1_backdrop_source.hpp"\n'+text if '#include "at1_backdrop_source.hpp"\n' not in text else text
