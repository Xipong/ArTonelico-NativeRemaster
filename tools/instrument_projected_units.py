"""Publish the remaining source-projected shapes before transport allocation.

Five field families already have WorldDraw owners in the scene stage. This
stage owns the seven remaining source authors, and removes all eleven unused
siblings after a whole-ELF direct-call and literal-pointer census.
"""
from __future__ import annotations
import hashlib
import re
import struct

ELF_SHA256 = '2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15'
# The complete data census has three integer collisions inside packed artwork,
# with no entry-point pointers. Pin their positions as well as the entire ELF;
# they are never interpreted as addresses or consulted by the runtime.
ART_INTEGER_COLLISIONS={(0x64c730,0x157100),(0x69126c,0x15599c),(0x6c1404,0x1558f8)}
SPANS = {
    'unit_0015.cpp': (
        (0x155634,0x15573c,'line','90c0d1d32714169f855dcb9fd9d17885950af1d399b11ceb6f9b28482094fcc3'),
        (0x15573c,0x15586c,None,'8ba921ee294e6e765cc164f78a9aaec31c90c43a83a22a17992e44ed599672b2'),
        (0x15586c,0x155a04,None,'04236419241fa75706c1d93a16b8dd77e093ed04a739e9f333b1b7a7edfb548c'),
        (0x155a04,0x155b64,None,'e633b03f07c756cf721c2be9d2ed92f6a54833cc6fb842c998d20950c2c668a6'),
        (0x155b64,0x155c58,'rectangle','822a1d4484d1d6e63746502505ebb6f794ea1990eedf366f1f952f9e5a1866b8'),
        (0x155c58,0x155eb8,'color_strip','a7bd03b528791a86586113cf55f3279a4375e123765d64c574edf3c4f1b75a7a'),
        (0x156440,0x1566d4,None,'151c25f053e156c7c7ec4bd0499ce92e8596a4496c8f91fe184111a922a87ddd'),
        (0x1566d4,0x156904,None,'a43ea6dd225e579503228a629020c3a1e586b87f1d5196032910dbe58621f42d'),
        (0x156904,0x156b64,None,'4c6f2916364433c936dc9b2b93735651d845caf7ab5f1ace0c9c5ddf9e0b1179'),
        (0x156b64,0x156d74,'projective_strip','6ff7712e797edcebc8cb8eebc680575f192e9bb07268493aae3dd522bb4fc434'),
        (0x156d74,0x156fa0,None,'8b25040b9b7a31c07b095bf5b733e4cf13ac59695cfa4ff279ec8204832ac4d6'),
        (0x156fa0,0x1571b4,None,'5178d113bc854e82689501dcc1bd6fd18a08215f4e28b06d3b88230a27373a39'),
        (0x1571b4,0x157394,'textured_rectangle','b203be8334d9eb6bd446f067b9dd24f875a1638c1569c88880d53377c30c55ea'),
        (0x157fc8,0x158000,'surface_rectangle_entry','467dd6e2fcea44889989fe7ca2fa69d78653243b8502079e96fbd1dfd9386a40'),
    ),
    'unit_0016.cpp': (
        (0x158000,0x15811c,'surface_rectangle','b8fdec8289d333e9e158ed391f1262a3566287fff7cd139348d962054037bc38'),
        (0x15811c,0x1582e4,'surface_strip','e41427068a4996a05d2868c10c2eb40463ce1daf829f45ed263237ef70bca55d'),
        (0x1582e4,0x158420,None,'915a4ac5e67629ca2ce3e082bd49738b588cd5f2976632aafa7477fc772a7ce8'),
        (0x158420,0x1585c0,None,'79bf7cf32217b778d342fad30a38ac0b577e8b515d5debc940413c52af7ab6c9'),
        (0x1585c0,0x15873c,None,'9b7804490a4c2e148531d1d10e4c66082cde29974b70d01f8d3204dc0984854d'),
    ),
}


def block(text, first, last):
    start=f'L_{first:08X}:\n'
    if text.count(start)!=1:raise ValueError('projected author start changed')
    begin=text.index(start)
    if last==0x158000:
        end=text.index('\n}\n\n}',begin)
    else:
        finish=f'L_{last:08X}:\n'
        if text.count(finish)!=1:raise ValueError('projected author end changed')
        end=text.index(finish)
    if begin>=end:raise ValueError('projected author boundaries reversed')
    return text[begin:end]


def validate_elf(elf):
    if len(elf)!=9974324 or hashlib.sha256(elf).hexdigest()!=ELF_SHA256:
        raise ValueError('projected source requires the authenticated retail ELF')
    dead=[(a,b) for spans in SPANS.values() for a,b,owner,_ in spans if owner is None]
    addresses={target for first,last in dead for target in range(first,last,4)}
    pointers={target|alias for target in addresses for alias in (0,0x20000000,0x30000000,0x80000000,0xa0000000)}
    jumps={(op<<26)|(target>>2) for target in addresses for op in (2,3)}
    # No outside J/JAL or literal source pointer enters any byte of a dead
    # author, including internal labels. Self loops disappear with the body.
    # Interpret executable words as MIPS instructions, never as pointers:
    # a shift instruction can have the same integer value as a code address.
    # Literal pointers are checked in every allocated file-backed data section.
    section_offset=struct.unpack_from('<I',elf,32)[0]
    section_size,section_count=struct.unpack_from('<HH',elf,46)
    for section in range(section_count):
        _,kind,flags,base,offset,size,*_=struct.unpack_from('<10I',elf,section_offset+section*section_size)
        if not flags&2 or kind==8:continue
        constants={}
        for at in range(0,size//4*4,4):
            word=struct.unpack_from('<I',elf,offset+at)[0];pc=base+at
            hit=(word in jumps) if flags&4 else (word in pointers and (pc,word) not in ART_INTEGER_COLLISIONS)
            if flags&4:
                op,rs,rt=word>>26,(word>>21)&31,(word>>16)&31
                if op==15:constants[rt]=(word&65535)<<16
                elif op in (9,25,13) and rs in constants:
                    low=word&65535
                    value=(constants[rs]|low) if op==13 else (constants[rs]+(low if low<32768 else low-65536))&0xffffffff
                    constants[rt]=value;hit|=value in pointers
                elif op not in (2,3,4,5,6,7,40,41,43,44,45,46,47,55,63):
                    constants.pop((word>>11)&31 if op==0 else rt,None)
                if op in (2,3,4,5,6,7) or (op==0 and word&63 in (8,9)):constants.clear()
            if hit and not any(a<=pc<b for a,b in dead):
                raise ValueError(f'retired projected source has an outside caller at {pc:#x}')


def retired(old):
    labels=re.findall(r'^(L_[0-9A-F]{8}):$',old,re.M)
    return ''.join(label+':\n' for label in labels)+'    ps2::projected_source::retired_continuation();\n'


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
    body=body.replace(f'L_{first:08X}:\n',f'L_{first:08X}:\n    ps2::projected_source::require_source();\n',1)
    if owner=='surface_rectangle_entry':return body
    if owner in ('line','rectangle','color_strip'):
        end,restore={'line':(0x15572c,64),'rectangle':(0x155c48,64),'color_strip':(0x155ea8,96)}[owner]
        anchor='    set32(c.r[15], ld32((c.r[16].w[0] + 48u)));\n'
        body=replace_tail(body,anchor,end,owner,restore)
    elif owner=='projective_strip':
        loop=body.index('L_00156CEC:\n')
        store=body.index('    st128((c.r[13].w[0]) & ~15u, c.vu0.vf[4]);',loop)
        source_math=body[loop+len('L_00156CEC:\n'):store]
        start=body.index('L_00156C6C:\n')
        end=body.index('L_00156D60:\n')
        body=body[:start]+('L_00156C6C:\n    c.r[12].d[0]=0;\n    c.budget-=27;\n'
            'L_00156CEC:\n    if(!ps2::projected_source::projective_strip(c,[](ps2::Cpu &c) {\n'+source_math+
            '    }))return;\n    goto L_00156D60;\nL_00156C88:\nL_00156C94:\n'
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
    return body


def instrument_unit(name,text,elf):
    if name not in SPANS:return text
    if 'projected_source::' in text:raise ValueError('projected source already translated')
    validate_elf(elf)
    for first,last,owner,expected in SPANS[name]:
        old=block(text,first,last)
        if hashlib.sha256(old.encode()).hexdigest()!=expected:
            raise ValueError(f'complete projected source body changed: {first:#x}')
        text=text.replace(old,retired(old) if owner is None else transform(old,first,owner),1)
    return '#include "at1_projected_source.hpp"\n'+text
