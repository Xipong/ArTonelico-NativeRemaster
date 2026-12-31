"""Complete the clipped and fogged UI source writers after resource binding."""
from aot_stage import source_block as part, replace_retired_span
import re

SPANS=((0x114a90,0x114ccc),
       (0x114f94,0x1152d8),
       (0x11538c,0x1156c0))


def replace(text,first,last,new):
    return replace_retired_span(text,first,last,new,"throw std::runtime_error(\"Retired UI leaf continuation\");")


UNITS = ('unit_0005.cpp',)


def instrument_unit(name,text,elf):
    if name not in UNITS:return text
    old=part(text,0x114b90,0x114ccc)
    tail=old[old.index('    load_gprs64<16, 17, 18, 19, 20, 21, 22, 23, 31>(c, 29, 0);'):]
    text=replace(text,0x114b90,0x114ccc,
        'L_00114B90:\n    ps2::at1_ui_leaf_source::clipped(c);\n    c.budget-=5;\n'+tail)
    for first,last,method in ((0x115168,0x1152a8,'fog_quad(c,false)'),(0x115550,0x115690,'fog_quad(c,true)')):
        text=replace(text,first,last,f'L_{first:08X}:\n    ps2::at1_ui_leaf_source::{method};\n    c.budget-=75;\n    goto L_{last:08X};\n')
    # Source residency and tint calls remain. These preloads fed only the
    # removed capacity/flush branch, and never describe authored geometry.
    for first,last in SPANS:
        old=part(text,first,last)
        changed=re.sub(r'set32\(c.r\[15\], ld32\(\(c.r\[(?:16|17)\].w\[0\] \+ 48u\)\)\);','',old)
        text=text.replace(old,changed,1)
    # Slots 2/3 and 4 explicitly select display or captured surfaces. Keep tint,
    # clipping and continuations, without consulting image residency fields.
    old=part(text,0x114a90,0x114ccc)
    anchor='    c.r[14].sd[0] = static_cast<std::int16_t>(ld16((c.r[5].w[0])));\n'
    if old.count(anchor)!=1:raise ValueError('clipped capture source changed')
    changed=old.replace(anchor,
        '    if(unsigned(ld16(c.r[18].w[0]))-2u<3u) {\n'
        '        c.r[17].d[0]=ld16(c.r[18].w[0]);c.r[21].d[0]=c.r[9].d[0];c.budget-=50;goto L_00114B90;\n'
        '    }\n'+anchor,1)
    text=text.replace(old,changed,1)
    for pc,target,source,ready,emit in ((0x115090,0x1150c4,16,0x1150d4,0x115168),
                                        (0x115478,0x1154ac,17,0x1154bc,0x115550)):
        text=text.replace(f'L_{pc:08X}:\n',f'L_{pc:08X}:\n'
            '    if(c.r[14].w[0]-2u<3u) {\n'
            f'        c.r[5].d[0]=ld8(c.r[29].w[0]);c.budget-=9;goto L_{target:08X};\n'
            '    }\n',1)
        text=text.replace(f'L_{ready:08X}:\n',f'L_{ready:08X}:\n'
            f'    if(unsigned(ld16(c.r[{source}].w[0]))-2u<3u) {{\n'
            f'        c.r[18].d[0]=ld16(c.r[{source}].w[0]);c.budget-=25;goto L_{emit:08X};\n'
            '    }\n',1)
    return '#include "at1_ui_leaf_source.hpp"\n'+text
