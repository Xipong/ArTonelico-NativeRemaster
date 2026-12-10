"""Publish the completed source triangle/fan records and their test material.

12ED1C retains all source projection, clipping and ordering. These leaves own
the finished geometry; neither a packet cursor nor generic register execution
is involved. The retired projector belongs to the pinned retail image.
"""
from __future__ import annotations

from aot_stage import require_retail_elf as validate_elf
from aot_stage import retired_labels

from aot_stage import source_block as block
import re

SPANS={
    'unit_000D.cpp':(
        (0x135d78,0x135db0),
        (0x135de8,0x135e0c),
        (0x135e0c,0x135fcc),
        (0x135fcc,0x1361bc),
        (0x1361bc,0x136290),
        (0x136290,0x136384),
        (0x136aa0,0x137eec),
    ),
    'unit_0015.cpp':(
        (0x154d84,0x154e90),
    ),
}
def retired(old,keep=()):
    return retired_labels(old, keep, "ps2::geometry_record_source::retired_continuation();", always=True)


def instrument_unit(name,text,elf):
    if name not in SPANS:return text
    validate_elf(elf)
    for first,last in SPANS[name]:
        old=block(text,first,last)
        if first in (0x135d78,0x135de8):
            changed,count=re.subn(r'^    \{ c\.r\[31\].*?c\.pc = 0x0010694Cu;.*?\}\n','',old,flags=re.M)
            if count!=1:raise ValueError('source selector drain changed')
        elif first==0x136aa0:
            changed=retired(old)
        elif first==0x154d84:
            changed='L_00154D84:\n    ps2::geometry_record_source::test_material(c); return;\n'+retired(old,{first})
        elif first in (0x1361bc,0x136290):
            changed=(f'L_{first:08X}:\n    ps2::geometry_record_source::colored(c,{str(first==0x136290).lower()}); return;\n'+retired(old,{first}))
        else:
            point=0x135ebc if first==0x135e0c else 0x13607c
            start=old.index(f'L_{point:08X}:\n')
            end=old.index('    c.r[16].d[0] = ld64((c.r[29].w[0]));',start)
            output=old[start:end];tail=old[end:]
            tail=tail.replace(f'c.budget -= {58 if first==0x135e0c else 15};','c.budget -= 7;',1)
            changed=(old[:start]+f'L_{point:08X}:\n'
                f'    ps2::geometry_record_source::geometry(c,c.r[17].w[0],true,{str(first==0x135fcc).lower()});\n'
                f'    c.budget-={56 if first==0x135e0c else 68};\n'+tail+retired(output,{point}))
            changed=changed.replace('set32(c.r[15], ld32((c.r[16].w[0] + 48u)));','')
            changed=changed.replace(f'L_{first:08X}:\n',f'L_{first:08X}:\n    ps2::geometry_record_source::authenticate();\n',1)
            anchor='    c.r[19].d[0] = c.r[18].d[0] + 0ull;\n'
            changed=changed.replace(anchor,anchor+f'    if(c.r[18].w[0]>=2u && c.r[18].w[0]<=4u) {{c.budget-=10;goto L_{point:08X};}}\n',1)
        text=text.replace(old,changed,1)
    return '#include "at1_geometry_record_source.hpp"\n'+text
