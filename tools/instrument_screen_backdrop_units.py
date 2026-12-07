"""Finish the native backdrop owner after its source observers authenticate.

CPU backing allocation, loading, selection, alpha and geometry remain authored.
Image policy and RGB compaction replace the retired residency/transport leaves.
"""
from __future__ import annotations

from hashlib import sha256
import re
import struct

from instrument_fastboot_units import ELF_SHA256, ELF_SIZE

PINS = {
    'unit_000C.cpp': (
        (0x133b5c,0x133bf8,'0d467c427e7ca8e5d4333fa24696e5df17a04cb2749eb3f64a78e3ac058d4a19'),
        (0x133bf8,0x133c58,'b7b1f6afcd3e376f330e8e73e0a1bff36f2c98f12b656151927e1f4c3e3a6159'),
        (0x133c58,0x133cc8,'cb06eb87eee52fab009d5d5583f058fd2f6dc0ee22531b877bb39e921eb6d012'),
        (0x133e94,None,'2e685e0587a6107e106dc4597d8d0ecd516c293b00e349bc27b87e2a298c9d54'),
    ),
    'unit_000D.cpp': (
        (0x134000,0x134040,'a040fe669b1373497cc3217de94acccc3fc21501db15cdffbaa441fe7540bfbb'),
        (0x134304,0x134380,'b0c955a124c692b037274c643ba38d272b208a1c64b3bca17d0d770b27186220'),
        (0x134590,0x1348d0,'57f2c8f0cb39f24340dbddb1418a9b328cafbc25fbef69a4c64b611656519fe0'),
        (0x134c34,0x134cd0,'569af82633b29e12bfc42bc92be703e0fe0b75faf9e0811d45001e6a5b29f795'),
        (0x13520c,0x135474,'c6833c8ba54613a478dc23b510d8ad8384f86383250ffa29aac56f536f3f0d59'),
    ),
    'unit_0004.cpp': (
        (0x111880,0x111900,'8e1181417540b9eb2f7a015f6b1440a83eef5c2bc418a7d26853bd9d37484b5e'),
    ),
}
CALLERS={
    0x133b5c:(0x133c38,), 0x133bbc:(0x133c74,), 0x133e94:(0x133ba4,0x134ce4),
    0x13520c:(0x134324,), 0x13531c:(0x134330,),
    0x1353a4:(0x134350,), 0x135434:(0x134368,),
}
NS='ps2::at1_backdrop_source'


def block(text,first,last):
    marker=f'L_{first:08X}:\n'
    if text.count(marker)!=1:raise ValueError('native backdrop start drift')
    a=text.index(marker)
    end=f'L_{last:08X}:\n' if last is not None else '\n}'
    b=text.index(end,a+len(marker))
    return text[a:b]


def exact(text,old,new):
    if text.count(old)!=1:raise ValueError('native backdrop seam drift: '+old[:100])
    return text.replace(old,new,1)


def retired(old,keep=()):
    labels=[int(x,16) for x in re.findall(r'^L_([0-9A-F]{8}):$',old,re.M)]
    labels=[x for x in labels if x not in keep]
    return ''.join(f'L_{x:08X}:\n' for x in labels)+(
        '    throw std::runtime_error("Retired backdrop transport continuation");\n' if labels else '')


def replace(text,first,last,new,keep=()):
    old=block(text,first,last)
    return exact(text,old,new+retired(old,keep))


def validate_elf(elf):
    if len(elf)!=ELF_SIZE or sha256(elf).hexdigest()!=ELF_SHA256:
        raise ValueError('native backdrop requires the pinned retail ELF')
    calls={pc:[] for pc in CALLERS}
    pointers={pc|alias for pc in calls for alias in (0,0x20000000,0x30000000,0x80000000,0xa0000000)}
    for offset,(word,) in enumerate(struct.iter_unpack('<I',elf[:len(elf)//4*4])):
        if word in pointers:raise ValueError('retired backdrop leaf acquired an indirect owner')
        target=(word&0x3ffffff)*4
        if word>>26 in (2,3) and target in calls:calls[target].append(offset*4+0xff000)
    if {pc:tuple(sites) for pc,sites in calls.items()}!=CALLERS:
        raise ValueError('native backdrop caller census changed')


def instrument_unit(name,text,elf):
    if name not in PINS:return text
    validate_elf(elf)
    for first,last,pin in PINS[name]:
        authored=block(text,first,last)
        if first==0x111880:
            # The earlier movie stage binds its own explicit record owner.
            # Strip only that known observer for the immutable body proof.
            authored=authored.replace('    if (ps2::at1_ui_texture_source::prepare_record_sprite(c)) goto L_00111900;\n','',1)
        if sha256(authored.encode()).hexdigest()!=pin:
            raise ValueError(f'native backdrop complete predecessor drift at {first:#x}')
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
