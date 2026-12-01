"""Translate the captured surface owner and its remaining curve author."""
from hashlib import sha256
import re

SPANS={'unit_0020.cpp': ((1584312, 1585700), (1586800, 1587124)), 'unit_0081.cpp': ((3170668, 3174292),)}
PINS={1584312: 'd52a2b0f4a34e56fa9a60fb9fa5726a3b6158a7692725b8acb3ab6a618e728ad', 1586800: '07adfe51b50c678ec518dec6cd900a3adda577ad060041398a4ce54090459088', 3170668: 'c27e9292c9c38e021b1ba93b240d827576fb9c7f3c8c3999db6ff3ba5c99b100'}

def part(text,first,last):
    a,b=f'L_{first:08X}:\n',f'L_{last:08X}:\n'
    if text.count(a)!=1 or text.count(b)!=1:raise ValueError('capture source span missing')
    return text[text.index(a):text.index(b)]

def replace(text,first,last,new):
    old=part(text,first,last)
    labels=re.findall(r'^(L_[0-9A-F]{8}):$',old,re.M)
    retained=set(re.findall(r'^(L_[0-9A-F]{8}):$',new,re.M))
    retired=''.join(label+':\n' for label in labels if label not in retained)
    if retired:retired+='    throw std::runtime_error("Retired capture source continuation");\n'
    return text.replace(old,new+retired,1)

def exact(text,old,new):
    if text.count(old)!=1:raise ValueError('capture source caller drift')
    return text.replace(old,new,1)

def instrument_unit(name,text,elf):
    if name not in SPANS:return text
    for first,last in SPANS[name]:
        if sha256(part(text,first,last).encode()).hexdigest()!=PINS[first]:
            raise ValueError(f'complete capture source AOT changed: {first:#x}')
    if name=='unit_0020.cpp':
        for first,last,method in ((0x182cb8,0x182ce8,'initialize'),(0x182ce8,0x182e10,'allocate'),
                (0x182e10,0x182e68,'retire'),(0x182e68,0x182ff0,'begin'),
                (0x182ff0,0x183100,'restore'),(0x183100,0x183224,'capture')):
            text=replace(text,first,last,f'L_{first:08X}:\n    ps2::at1_capture_source::{method}(c);return;\n')
        text=exact(text,'L_00183754:\n','L_00183754:\n    ps2::at1_capture_source::select(c.r[18].w[0]);\n')
    else:
        for reg in (16,21):
            old=f'    c.r[15].d[0] = ld16((c.r[{reg}].w[0] + 44u));\n'
            text=exact(text,old,f'    c.r[15].d[0] = ps2::at1_capture_source::allocated(c.r[{reg}].w[0]+24u);\n')
        for first,last,target,cost in ((0x3067d0,0x306830,0x30688c,21),(0x306be0,0x306c48,0x306ca4,23)):
            old=part(text,first,last)
            line='    set32(c.r[15], 0u + 320u);\n'
            changed=exact(old,line,f'    if(c.r[19].w[0]==4u){{c.budget-={cost};goto L_{target:08X};}}\n'+line)
            text=exact(text,old,changed)
        for first,last,projected,again in ((0x30688c,0x306bbc,True,0x3067d0),
                                         (0x306ca4,0x306ee0,False,0x306be0)):
            new=f'L_{first:08X}:\n    if(ps2::at1_capture_source::fan(c,{str(projected).lower()})){{\n'
            if projected:new+='        set32(c.r[13],ld32(c.r[29].w[0]+40u));\n'
            new+=f'        if(c.budget<0 && preempt(c)){{c.pc=0x{again:08X}u|kUnwind;return;}}\n'
            new+=f'        goto L_{again:08X};\n    }}\n    goto L_00306EE0;\n'
            text=replace(text,first,last,new)
    return '#include "at1_capture_source.hpp"\n'+text
