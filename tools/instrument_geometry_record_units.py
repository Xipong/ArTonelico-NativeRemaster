"""Publish the completed source triangle/fan records and their test material.

12ED1C retains all source projection, clipping and ordering. These leaves own
the finished geometry; neither a packet cursor nor generic register execution
is involved. The unused older projector is retired with a full ELF census.
"""
from __future__ import annotations

import hashlib
import re
import struct

ELF_SHA256='2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15'
SPANS={
    'unit_000D.cpp':(
        (0x135d78,0x135db0,'25b71988e18aee33a7c2aad57e015def9477dc746a6add55a22f0701a21a9b5a'),
        (0x135de8,0x135e0c,'eb1c8ac0f1d77c97ae124552fad579372ce51edf41eefee15c1ee6e48661fbe9'),
        (0x135e0c,0x135fcc,'c125c6471f9662df02a9a5cbe94ab6434a8b1cbffb623492286f65bbfd9dd1d8'),
        (0x135fcc,0x1361bc,'6e2050725be5a3bba937f10654dd24ce821f125e5953de989302dfcc91f7cdd4'),
        (0x1361bc,0x136290,'d612c15f7d01ce084c19a51ece96fe29961d8a5eac5e3c3eb5d3d01b1607e005'),
        (0x136290,0x136384,'f2546870c03b9af6f90ef334a38eacd2edb68c765ac23c1c78e3cb1a857cdc50'),
        (0x136aa0,0x137eec,'1b5d6c26a7748433fb3d00c037b20c4951e19aca50ad4c87d95908a153c67cbc'),
    ),
    'unit_0015.cpp':(
        (0x154d84,0x154e90,'ba57a8e3e9f7bdc85d9f5f12f8666e5112db0e71b93cbc07df49c73c4297d434'),
    ),
}
# These integers are file sizes (the first three) and embedded bitmap pixels,
# not pointers. The source file tables identify M000_010.sfd/main_fade_va.bin;
# every value/location is pinned by the complete retail image above.
DATA_INTEGERS={
    (0x3e6e74,0x137800),(0x409978,0x13753d),(0x409cc0,0x13753d),
    (0x65eca0,0x137100),(0x674484,0x136dff),(0x674e10,0x137100),
    (0x68b6bc,0x136ffd),(0x693770,0x137310),(0x6a6998,0x137bef),
    (0x6a734c,0x137cff),(0x6b79b0,0x137310),(0x6bb9e0,0x137555),
    (0x6c1aac,0x137511),(0x6d3524,0x13716f),(0x6df464,0x137100),
    (0x6e0718,0x136bff),
}


def block(text,first,last):
    begin,end=f'L_{first:08X}:\n',f'L_{last:08X}:\n'
    if text.count(begin)!=1 or text.count(end)!=1 or text.index(begin)>=text.index(end):
        raise ValueError('geometry record source boundaries changed')
    return text[text.index(begin):text.index(end)]


def validate_elf(elf):
    if len(elf)!=9974324 or hashlib.sha256(elf).hexdigest()!=ELF_SHA256:
        raise ValueError('geometry records require the pinned retail ELF')
    first,last=0x136aa0,0x137eec
    section_offset=struct.unpack_from('<I',elf,32)[0]
    section_size,section_count=struct.unpack_from('<HH',elf,46)
    for section in range(section_count):
        _,kind,flags,base,offset,size,*_=struct.unpack_from('<10I',elf,section_offset+section*section_size)
        if not flags&2 or kind==8:continue
        constants={}
        for at in range(0,size//4*4,4):
            word=struct.unpack_from('<I',elf,offset+at)[0];pc=base+at
            hit=not flags&4 and first<=word&0x1fffffff<last and (pc,word) not in DATA_INTEGERS
            if flags&4:
                op,rs,rt=word>>26,(word>>21)&31,(word>>16)&31
                hit=op in (2,3) and first<=(word&0x3ffffff)*4<last
                if op==15:constants[rt]=(word&65535)<<16
                elif op in (9,25,13) and rs in constants:
                    low=word&65535
                    value=(constants[rs]|low) if op==13 else (constants[rs]+(low if low<32768 else low-65536))&0xffffffff
                    constants[rt]=value;hit|=first<=value&0x1fffffff<last
                elif op not in (2,3,4,5,6,7,40,41,43,44,45,46,47,55,63):
                    constants.pop((word>>11)&31 if op==0 else rt,None)
                if op in (2,3,4,5,6,7) or (op==0 and word&63 in (8,9)):constants.clear()
            if hit and not first<=pc<last:
                raise ValueError(f'retired source projector acquired a caller at {pc:#x}')


def retired(old,keep=()):
    labels=[label for label in re.findall(r'^(L_[0-9A-F]{8}):$',old,re.M) if int(label[2:],16) not in keep]
    return ''.join(label+':\n' for label in labels)+'    ps2::geometry_record_source::retired_continuation();\n'


def instrument_unit(name,text,elf):
    if name not in SPANS:return text
    validate_elf(elf)
    for first,last,pin in SPANS[name]:
        old=block(text,first,last)
        if hashlib.sha256(old.encode()).hexdigest()!=pin:
            raise ValueError(f'complete geometry record source changed: {first:#x}')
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
