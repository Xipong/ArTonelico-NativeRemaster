"""Publish compact geometry reached by display/menu function pointers."""
from hashlib import sha256
import re
from resource_profile import load_profile,validate_elf

SPANS=((0x110080,0x1102f4,'de022caee9c4bdf24809f9a91c73cd7c8577d1d758f10bf966c11db1827191f7'),
       (0x1115e8,0x1116b8,'28c5a4376449f53595f9f04a37f928cdfb0fb146875b4ffa23c4153c09a0151a'),
       (0x1116b8,0x111788,'07017f417b2eff829681054e3c347a36bf8fbc755ae5b78afedafbdba4a51e86'))


def part(text,first,last):
    a,b=f'L_{first:08X}:\n',f'L_{last:08X}:\n'
    if text.count(a)!=1 or text.count(b)!=1:raise ValueError('callback screen source boundaries changed')
    return text[text.index(a):text.index(b)]


def retire(old,keep=()):
    labels=[pc for pc in re.findall(r'^L_([0-9A-F]{8}):$',old,re.M) if int(pc,16) not in keep]
    return ''.join(f'L_{pc}:\n' for pc in labels)+'    ps2::callback_screen_source::retired();\n'


def instrument_unit(name,text,elf):
    if name!='unit_0004.cpp':return text
    validate_elf(elf,load_profile())
    for a,b,pin in SPANS:
        if sha256(part(text,a,b).encode()).hexdigest()!=pin:raise ValueError(f'callback screen AOT changed: {a:#x}')
    for first,last,method in ((0x1115e8,0x1116b8,'false'),(0x1116b8,0x111788,'true')):
        old=part(text,first,last)
        text=text.replace(old,f'L_{first:08X}:\n    ps2::callback_screen_source::line(c,{method}); return;\n'+retire(old,{first}),1)
    old=part(text,0x110080,0x1102f4)
    changed=old
    tags=part(changed,0x110094,0x1100ac)
    changed=changed.replace(tags,'L_00110094:\n    c.budget-=6;goto L_001100AC;\n'+retire(tags,{0x110094}),1)
    changed=changed.replace('set32(c.r[15], ld32((c.r[16].w[0] + 48u)));','')
    changed=changed.replace('L_001100B0:\n','L_001100B0:\n    if(c.r[5].w[0]>=2u && c.r[5].w[0]<=4u)goto L_0011013C;\n',1)
    start=changed.index('L_0011013C:\n')
    end=changed.index('    c.r[16].d[0] = ld64((c.r[29].w[0] + 16u));',start)
    output=changed[start:end]
    changed=changed[:start]+('L_0011013C:\n    ps2::callback_screen_source::rectangle(c);\n'
                            '    c.budget-=92;\n')+changed[end:]+retire(output,{0x11013c})
    changed=changed.replace('L_00110080:\n','L_00110080:\n    ps2::callback_screen_source::authenticate();\n',1)
    text=text.replace(old,changed,1)
    return '#include "at1_callback_screen_source.hpp"\n'+text
