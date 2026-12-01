"""Remove VRAM eviction and select ordinary images by native publication.

Every live draw author already owns its geometry. Its former residency arm
has no output: 10D954 only stamps the retired page LRU. Remove that arm's
page arguments, callback and continuation, and ask the source image owner
whether the required image/palette has actually been published.
"""
from __future__ import annotations

from collections import deque
from functools import lru_cache
from hashlib import sha256
import re
import struct

from instrument_fastboot_units import ELF_SHA256,ELF_SIZE

SITES = {
    'unit_0003.cpp': (0x10f834,0x10fadc,0x10fde0),
    'unit_0004.cpp': (0x1100d4,0x110aac,0x11147c,0x111898,0x111b84,0x111db0,0x11213c,0x1122e4,0x113f84),
    'unit_0005.cpp': (0x1145e8,0x114888,0x114b2c,0x114d74,0x115104,0x1154ec,0x115ad8,0x116120),
    'unit_0006.cpp': (0x119f9c,),
    'unit_0007.cpp': (0x11c788,0x11d4fc),
    'unit_0008.cpp': (0x120428,0x120618,0x1208a4,0x120b64),
    'unit_0009.cpp': (0x126704,0x126a30,0x127e7c),
    'unit_000A.cpp': (0x128180,0x128534),
    'unit_000B.cpp': (0x12cef4,),
    'unit_000D.cpp': (0x135e58,0x136018,0x137230,0x137320,0x1377e0,0x1378d0,0x137b84,0x137c78),
    'unit_0015.cpp': (0x155f68,0x15628c,0x15651c,0x156750,0x1569ac,0x156c04,0x156e24,0x157050,0x157230,0x157448,0x157794,0x157b58,0x157dc8),
    'unit_0017.cpp': (0x15c1d4,0x15c918,0x15d01c,0x15d6e0,0x15de7c),
    'unit_0018.cpp': (0x162434,0x1625fc),
    'unit_001A.cpp': (0x16951c,0x16bdac),
    'unit_0020.cpp': (0x181b24,0x181c10,0x181e1c,0x181f44),
    'unit_0032.cpp': (0x1cbdf8,0x1cbfb8),
    'unit_0033.cpp': (0x1ccc98,0x1ccd88),
    'unit_007C.cpp': (0x2f2e70,),
    'unit_0081.cpp': (0x306828,0x306c40),
}
FIRST,LAST=0x10d804,0x10dd30
FAMILY_PIN='b92345808ad0b6c8fc58eab3316c0d7868f0be84140aa28cf1ed4739a75f9b42'
CALLERS={
    0x10d804:(0x1067f8,0x1068fc),
    0x10d840:(0x10d9d0,),
    0x10d908:(0x10d96c,0x10dab4,0x10dafc),
    0x10d954:tuple(sorted(pc for sites in SITES.values() for pc in sites)),
    0x10d980:(0x10a67c,0x10cc78,0x133b8c,0x15097c,0x179af8,0x179f8c,0x17a504,0x17aa20,0x17acc0,0x182d74),
    0x10db38:(0x10a594,0x10cde4),
}


@lru_cache(maxsize=1)
def authenticate(elf):
    if len(elf)!=ELF_SIZE or sha256(elf).hexdigest()!=ELF_SHA256:
        raise ValueError('texture source retirement requires the pinned retail ELF')
    calls={pc:[] for pc in CALLERS}
    high=[deque() for _ in range(32)]
    for pc in range(0x100000,0x3df560,4):
        word=struct.unpack_from('<I',elf,pc-0xff000)[0]
        op,rs,rt=word>>26,(word>>21)&31,(word>>16)&31
        target=(word&0x3ffffff)*4
        if op in (2,3) and FIRST<=target<LAST:
            if target not in calls:raise ValueError('texture eviction acquired an interior owner')
            calls[target].append(pc)
        if op==15:high[rt].append((pc,(word&65535)<<16))
        if op in (8,9,13,24,25):
            while high[rs] and high[rs][0][0]<pc-1024:high[rs].popleft()
            low=word&65535
            for _,base in high[rs]:
                value=(base|low) if op==13 else base+(low if low<32768 else low-65536)
                if FIRST<=value&0x1fffffff<LAST:
                    raise ValueError('texture eviction acquired a constructed callback')
    if {target:tuple(sites) for target,sites in calls.items()}!=CALLERS:
        raise ValueError('texture eviction source caller census changed')
    for (word,) in struct.iter_unpack('<I',elf[0x3e6d30-0xff000:0xa7a6b8-0xff000]):
        if FIRST<=word&0x1fffffff<LAST:
            raise ValueError('texture eviction acquired a data pointer')


def replace_once(text,old,new):
    if text.count(old)!=1:raise ValueError('texture source seam changed: '+old[:100])
    return text.replace(old,new,1)


def remove_touch(text,pc):
    continuation=pc+8
    call=(f'    {{ c.r[31].sd[0] = static_cast<std::int32_t>(0x{continuation:08X}u); '
          'c.r[5].d[0] = ld16((c.r[14].w[0] + 26u));  '
          'if (depth < kMaxDepth) unit_0003(c, 175u, depth + 1u); '
          'else { c.pc = 0x0010D954u; return; } '
          f'if (c.pc != 0x{continuation:08X}u) [[unlikely]] return; }}\n')
    if call not in text:return text
    at=text.index(call)
    image_load='    set32(c.r[15], ld32((c.r[14].w[0])));\n'
    first=text.rfind(image_load,0,at)
    if first<0 or at-first>1800:raise ValueError('texture source image condition moved')
    condition='const bool t = c.r[15].sd[0] < 0;'
    prefix=text[first:at]
    prefix=replace_once(prefix,image_load,'')
    prefix=replace_once(prefix,condition,'const bool t = !ps2::at1_texture_manager::image_ready(c.r[14].w[0]);')
    text=text[:first]+prefix+text[at:]
    # The committed/requested palette bank comparison remains source state.
    # Readiness is an acknowledged native publication, never a VRAM page.
    at=text.index(call)
    palette_load='    set32(c.r[15], ld32((c.r[13].w[0] + 4u)));\n'
    first=text.find(palette_load,at)
    if first<0 or first-at>3500:raise ValueError('texture source palette condition moved')
    last=text.find(condition,first)
    if last<0 or last-first>350:raise ValueError('texture source palette branch moved')
    end=last+len(condition)
    prefix=text[first:end]
    prefix=replace_once(prefix,palette_load,'')
    prefix=replace_once(prefix,condition,'const bool t = !ps2::at1_texture_manager::palette_ready(c.r[13].w[0]);')
    text=text[:first]+prefix+text[end:]
    tail=f'L_{continuation:08X}:\n'
    delay=(f'    goto L_{continuation:08X};\nL_{pc+4:08X}:\n'
           '    c.r[5].d[0] = ld16((c.r[14].w[0] + 26u));\n'
           '    c.budget -= 1;\n'+tail)
    at=text.index(call)+len(call)
    end=text.index(tail,at)+len(tail)
    old_tail=text[at:end]
    if old_tail not in (tail,delay):raise ValueError('texture source return seam changed')
    old='    c.r[4].d[0] = ld16((c.r[14].w[0]));\n    c.budget -= 3;\n'+call+old_tail
    labels=''.join(label+':\n' for label in re.findall(r'^(L_[0-9A-F]{8}):$',old_tail,re.M))
    new=(f'    c.budget-=3;goto AT1_NATIVE_IMAGE_{continuation:08X};\n'
         +labels+
         '    throw std::runtime_error("Retired texture residency continuation");\n'
         f'AT1_NATIVE_IMAGE_{continuation:08X}:\n')
    return replace_once(text,old,new)


def instrument_unit(name,text,elf):
    if name not in SITES:return text
    authenticate(elf)
    for pc in SITES[name]:text=remove_touch(text,pc)
    if name=='unit_0003.cpp':
        first=text.index(f'L_{FIRST:08X}:\n');last=text.index(f'L_{LAST:08X}:\n',first)
        old=text[first:last]
        if sha256(old.encode()).hexdigest()!=FAMILY_PIN:
            raise ValueError('complete texture eviction family changed')
        labels=re.findall(r'^L_([0-9A-F]{8}):$',old,re.M)
        new=''.join(f'L_{label}:\n' for label in labels)
        new+='    throw std::runtime_error("Retired texture eviction entry");\n'
        text=text[:first]+new+text[last:]
    source=re.sub(r'^// AT1_SOURCE[^\n]*\n','',text,flags=re.M)
    if re.search(r'\bunit_0003\(c,\s*175u',source):
        raise ValueError('unowned source texture residency call survived')
    return '#include "at1_texture_manager.hpp"\n'+text


def validate_final(files):
    units={name:value.decode('ascii') if isinstance(value,bytes) else value
           for name,value in files.items() if re.fullmatch(r'unit_[0-9A-F]{4}\.cpp',name)}
    slots={name[:-4]:{int(slot):int(pc,16) for slot,pc in
                    re.findall(r'case (\d+)u: goto L_([0-9A-F]{8});',text)}
           for name,text in units.items()}
    surviving=[]
    for name,text in units.items():
        source=re.sub(r'^// AT1_SOURCE[^\n]*\n','',text,flags=re.M)
        for target,entry in re.findall(r'\b(unit_[0-9A-F]{4})\(c,\s*(\d+)u',source):
            pc=slots.get(target,{}).get(int(entry),0)
            if FIRST<=pc<LAST:surviving.append((name,pc))
        for target in re.findall(r'\bc\.pc\s*=\s*(0x[0-9a-fA-F]+)u',source):
            pc=int(target,16)
            if FIRST<=pc<LAST:surviving.append((name,pc))
    if surviving:
        detail=', '.join(f'{name}->{pc:#x}' for name,pc in sorted(set(surviving)))
        raise ValueError('live source calls retired texture eviction: '+detail)
