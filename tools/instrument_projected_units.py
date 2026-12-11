"""Publish the remaining source-projected shapes before transport allocation.

Five field families already have WorldDraw owners in the scene stage. This
stage owns the seven remaining source authors, and removes all eleven unused
siblings after a whole-ELF direct-call and literal-pointer census.
"""
from __future__ import annotations

from aot_stage import require_retail_elf as validate_elf, retired_labels, source_block
import re

# The complete data census has three integer collisions inside packed artwork,
# with no entry-point pointers. Pin their positions as well as the entire ELF;
# they are never interpreted as addresses or consulted by the runtime.
SPANS = {
    'unit_0015.cpp': (
        (0x155634,0x15573c,'line'),
        (0x15573c,0x15586c,None),
        (0x15586c,0x155a04,None),
        (0x155a04,0x155b64,None),
        (0x155b64,0x155c58,'rectangle'),
        (0x155c58,0x155eb8,'color_strip'),
        (0x156440,0x1566d4,None),
        (0x1566d4,0x156904,None),
        (0x156904,0x156b64,None),
        (0x156b64,0x156d74,'projective_strip'),
        (0x156d74,0x156fa0,None),
        (0x156fa0,0x1571b4,None),
        (0x1571b4,0x157394,'textured_rectangle'),
        (0x157fc8,0x158000,'surface_rectangle_entry'),
    ),
    'unit_0016.cpp': (
        (0x158000,0x15811c,'surface_rectangle'),
        (0x15811c,0x1582e4,'surface_strip'),
        (0x1582e4,0x158420,None),
        (0x158420,0x1585c0,None),
        (0x1585c0,0x15873c,None),
    ),
}
UNITS=(*SPANS,'unit_0030.cpp')


def producer(body):
    first=body.index('    set32(c.r[12], c.r[17].w[0] + 960u);\n')
    last=body.index('    st32((c.r[17].w[0] + 1156u), 0u);\n',first)
    old=body[first:last]
    if old.count('vu::')!=32 or old.count('ld128')!=20 or old.count('st128')!=8:
        raise ValueError('projected camera producer drift')
    return body[:first]+'    ps2::projected_source::prepare_camera(c,c.r[17].w[0]);\n'+body[last:]


def block(text, first, last):
    return source_block(text, first, None if last == 0x158000 else last)


def retired(old):
    return retired_labels(old, (), 'ps2::projected_source::retired_continuation();', always=True)


def replace_tail(body,begin,end,owner,restore=None):
    start=body.index(begin)
    stop=body.index(f'L_{end:08X}:\n')
    old=body[start:stop]
    labels=re.findall(r'^(L_[0-9A-F]{8}):$',old,re.M)
    # The first label is the new native publication point. Every other old
    # packet continuation is unreachable and has no executable body.
    first=(labels.pop(0)+':\n') if begin.startswith('L_') else ''
    new=first+f'    ps2::projected_source::{owner}(c);\n'
    if restore is not None:new+=f'    c.r[16].d[0] = ld64((c.r[29].w[0] + {restore}u));\n'
    new+=f'    goto L_{end:08X};\n'
    if labels:new+=''.join(label+':\n' for label in labels)+'    ps2::projected_source::retired_continuation();\n'
    return body[:start]+new+body[stop:]


def transform(body,first,owner):
    # Remove immutable output templates. Their artistic policy is now an
    # explicit source-owned Draw configuration, authenticated at cold load.
    template=re.compile(r'    c\.r\[15\]\.sd\[0\] = static_cast<std::int32_t>\(0x00990000u\);\n.*?(?=    set32\(c\.r\[(?:16|17)\], ld32\(\(c\.r\[4\]\.w\[0\]\)\)\);)',re.S)
    match=template.search(body)
    if owner!='surface_rectangle':
        if not match:raise ValueError('projected template boundary drift')
        instructions=len(match.group().splitlines())
        body=body[:match.start()]+body[match.end():]
        budget=re.search(r'c\.budget -= (\d+);',body)
        if not budget:raise ValueError('projected entry accounting drift')
        body=body[:budget.start()]+f'c.budget -= {int(budget[1])-instructions};'+body[budget.end():]
    if owner in ('line','rectangle','color_strip','surface_rectangle_entry','surface_strip'):
        reg=17 if owner=='surface_strip' else 16
        old=f'    set32(c.r[{reg}], ld32((c.r[4].w[0])));\n'
        if body.count(old)!=1:raise ValueError('projected retired environment read drift')
        body=body.replace(old,'',1)
        budget=re.search(r'c\.budget -= (\d+);',body)
        body=body[:budget.start()]+f'c.budget -= {int(budget[1])-1};'+body[budget.end():]
    observe=('ps2::projected_source::require_source();' if owner=='surface_rectangle'
             else f'ps2::projected_source::begin(c,0x{first:x}u);')
    body=body.replace(f'L_{first:08X}:\n',f'L_{first:08X}:\n    {observe}\n',1)
    if owner=='surface_rectangle_entry':return body
    if owner in ('line','rectangle','color_strip'):
        end,restore={'line':(0x15572c,64),'rectangle':(0x155c48,64),'color_strip':(0x155ea8,96)}[owner]
        anchor='    set32(c.r[15], ld32((c.r[16].w[0] + 48u)));\n'
        body=replace_tail(body,anchor,end,owner,restore)
    elif owner=='projective_strip':
        start=body.index('L_00156C6C:\n')
        end=body.index('L_00156D60:\n')
        body=body[:start]+('L_00156C6C:\n    c.r[12].d[0]=0;\n    c.budget-=27;\n'
            'L_00156CEC:\n    if(!ps2::projected_source::projective_strip(c))return;\n'
            '    goto L_00156D60;\nL_00156C88:\nL_00156C94:\n'
            '    ps2::projected_source::retired_continuation();\n')+body[end:]
    elif owner=='textured_rectangle':body=replace_tail(body,'L_00157298:\n',0x157380,owner)
    elif owner=='surface_rectangle':body=replace_tail(body,'L_00158040:\n',0x158108,owner,80)
    elif owner=='surface_strip':
        body=replace_tail(body,'    set32(c.r[15], ld32((c.r[17].w[0] + 48u)));\n',0x1582c0,owner)
    else:raise ValueError('unknown projected source owner')
    # Upload callback continuations no longer load a retired capacity counter
    # in their branch delay slot. The original source call/budget order remains.
    body=body.replace('set32(c.r[15], ld32((c.r[16].w[0] + 48u)));','')
    # Slots 2/3/4 select native display/capture surfaces. Their descriptors
    # cannot authorize image residency, palette selection or upload callbacks.
    if owner=='projective_strip':
        anchor='    set32(c.r[14], ld32((c.r[17].w[0] + 144u)));\n'
        body=body.replace(anchor,'    if(ld32(c.r[17].w[0]+144u)>=2u && ld32(c.r[17].w[0]+144u)<=4u)goto L_00156C6C;\n'+anchor,1)
    elif owner=='textured_rectangle':
        anchor='    c.r[5].sd[0] = static_cast<std::int16_t>(ld16((c.r[17].w[0] + 80u)));\n'
        body=body.replace(anchor,'    if(ld16(c.r[17].w[0]+80u)>=2u && ld16(c.r[17].w[0]+80u)<=4u)goto L_00157298;\n'+anchor,1)
    # Keep the source call/return and yield continuation, while removing the
    # generated register-machine projector from these seven owners.
    body=body.replace('unit_0016(c, 25u, depth + 1u);',
                      'ps2::projected_source::native_projector(c);')
    conversions=re.compile(r'    ld128\(\(c.r\[15\].w\[0\]\) & ~15u, c.vu0.vf\[4\]\);\n'
                           r'    vu::itof\(c.vu0, 15u, 5u, 4u, 0\);\n'
                           r'    st128\(\(c.r\[(14|18)\].w\[0\]\) & ~15u, c.vu0.vf\[5\]\);')
    body=conversions.sub(lambda m:f'    ps2::projected_source::convert_integer(c,c.r[{m[1]}].w[0],c.r[15].w[0]);',body)
    return body


def instrument_unit(name,text,elf):
    if name not in UNITS:return text
    if 'projected_source::' in text:raise ValueError('projected source already translated')
    validate_elf(elf)
    for first,last,owner in SPANS.get(name,()):
        old=block(text,first,last)
        text=text.replace(old,retired(old) if owner is None else transform(old,first,owner),1)
    if name=='unit_0016.cpp':
        for pc,resume in ((0x15873c,'false'),(0x158758,'true')):
            label=f'L_{pc:08X}:\n'
            if text.count(label)!=1:raise ValueError('projector continuation drift')
            text=text.replace(label,label+f'    if(ps2::projected_source::native_projector(c,{resume}))return;\n',1)
    if name=='unit_0030.cpp':
        old=block(text,0x1c2210,0x1c2428)
        text=text.replace(old,producer(old),1)
    return '#include "at1_projected_source.hpp"\n'+text
