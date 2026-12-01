"""Own the remaining colored-strip, textured-strip, panel and point records."""
from __future__ import annotations

import hashlib
import re

ELF_SHA256='2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15'
SPANS={
    'unit_0004.cpp':(
        (0x1104e8,0x11074c,'0f27b3d8fd18f4d4ff2ae4018c6f4ed1ddeb6555bdbe57c9a0c3f4147441d979'),
        (0x111b00,0x111d2c,'b3f9feb8df8b95d26478832a39b2210e2dfede39ef24eab89f8c669d0ea25fe7'),
    ),
    'unit_0008.cpp':(
        (0x123068,0x1231a8,'a7142cfa8f5a6f3b3aa4bde0d8d4741416232bba2588c32b08f90241af7f7048'),
        (0x123408,0x123550,'e55b65b2c1eb7021993a8cefb3d622d142e03871947759732424ac3046c636f7'),
    ),
}


def block(text,first,last):
    begin,end=f'L_{first:08X}:\n',f'L_{last:08X}:\n'
    if text.count(begin)!=1 or text.count(end)!=1 or text.index(begin)>=text.index(end):
        raise ValueError('native screen record source boundaries changed')
    return text[text.index(begin):text.index(end)]


def retired(text,keep=()):
    labels=[label for label in re.findall(r'^(L_[0-9A-F]{8}):$',text,re.M) if int(label[2:],16) not in keep]
    return ''.join(label+':\n' for label in labels)+'    ps2::screen_record_source::retired_continuation();\n'


def instrument_unit(name,text,elf):
    if name not in SPANS:return text
    if len(elf)!=9974324 or hashlib.sha256(elf).hexdigest()!=ELF_SHA256:
        raise ValueError('native screen records require the pinned retail ELF')
    for first,last,pin in SPANS[name]:
        old=block(text,first,last)
        if hashlib.sha256(old.encode()).hexdigest()!=pin:
            raise ValueError(f'complete screen record source changed: {first:#x}')
    if name=='unit_0004.cpp':
        old=block(text,0x1104e8,0x11074c)
        text=text.replace(old,'L_001104E8:\n    ps2::screen_record_source::colored_strip(c); return;\n'+
                          retired(old,{0x1104e8}),1)
        old=block(text,0x111b00,0x111d2c)
        begin=old.index('    c.r[15].sd[0] = static_cast<std::int32_t>(0x00950000u);')
        end=old.index('    set32(c.r[14], ld32((c.r[5].w[0] + 144u)));',begin)
        changed=(old[:begin]+old[end:]).replace('c.budget -= 21;','c.budget -= 15;',1)
        anchor='    set32(c.r[14], ld32((c.r[5].w[0] + 144u)));\n'
        changed=changed.replace(anchor,'    if(ld32(c.r[5].w[0]+144u)>=2u && ld32(c.r[5].w[0]+144u)<=4u) {c.r[17].d[0]=c.r[5].d[0];c.budget-=15;goto L_00111BEC;}\n'+anchor,1)
        changed=changed.replace('set32(c.r[15], ld32((c.r[16].w[0] + 48u)));','')
        begin=changed.index('L_00111BEC:\n')
        tail=changed.index('    c.r[16].d[0] = ld64((c.r[29].w[0] + 16u));',begin)
        output=changed[begin:tail]
        changed=changed[:begin]+'L_00111BEC:\n    ps2::screen_record_source::textured_strip(c);\n'+changed[tail:]
        changed+=retired(output,{0x111bec})
        text=text.replace(old,changed,1)
    else:
        old=block(text,0x123068,0x1231a8)
        begin=old.index('L_001230B8:\n')
        tail=old.index('    c.r[15].d[0] = ld64((c.r[17].w[0] + 7472u));',begin)
        output=old[begin:tail]
        changed=old[:begin]+'L_001230B8:\n    ps2::screen_record_source::panel(c);\n    c.budget-=20;\n'+old[tail:]
        changed+=retired(output,{0x1230b8})
        text=text.replace(old,changed,1)
        old=block(text,0x123408,0x123550)
        start=old.index('    set32(c.r[19], c.r[6].w[0] + 3u);')
        loop=old.index('L_001234B8:\n',start)
        obsolete=old[start:loop]
        changed=old[:start]+('    c.r[10].d[0]=0;c.r[11].d[0]=0;\n'
                            '    c.r[15].d[0]=c.r[17].d[0];c.budget-=41;\n'
                            '    goto L_001234B8;\n')+retired(obsolete)+old[loop:]
        first=changed.index('    set32(c.r[12], c.r[10].w[0] << 4);')
        end=changed.index('    set32(c.r[10], c.r[10].w[0] + 1u);',first)
        changed=changed[:first]+('    ps2::screen_record_source::point(c,c.r[17].w[0],c.r[11].w[0]);\n')+changed[end:]
        text=text.replace(old,changed,1)
    for first,_,_ in SPANS[name]:
        label=f'L_{first:08X}:\n'
        text=text.replace(label,label+'    ps2::screen_record_source::authenticate();\n',1)
    return '#include "at1_screen_record_source.hpp"\n'+text
