"""Remove source graphics siblings with no live direct or callback owner.

The pinned ELF caller/constructed-address census closes 26 author bodies.
Live indirect callbacks 110080/1115E8/1116B8 are owned by callback_screen;
they are deliberately outside these spans. 110FD4 has only the unreferenced
14311C caller; 116068 only 116038; 11C540/11D270 close under the unreferenced
143168,14BE34,14C524,14C6CC,1A0A10 roots, and 11C6F8 under 11D1EC.
All other retired entries have zero direct/constructed pointers. Numeric
0x1102F4 at 0x899C3C is embedded in an atlas data sequence, not a code table.

The SDK font component also closes under its unused debug controllers:
14D7F4/14E0EC -> 14EDE8 -> the 340360..341C40 font records and writers.
Its packet helpers 342988..342CE0 additionally served the already retired
movie author 14D078. The audited caller set belongs to the pinned retail ELF. CPU DMA helpers before 340360 and VU math after 341C40 remain.

FRAME/ZBUF, XYOFFSET and draw-environment builders in 33D6E0..33F350 close
under the migrated display/effect owners and the retired graphics SDK.
Their remaining page-count calls are internal to that closed component.
The live CSR/Vblank callback machinery and general CPU DMA are outside it.
"""
from hashlib import sha256
import re

ELF_SHA256='2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15'
SPANS={
 'unit_0004.cpp':(
    (0x1102f4,0x1104e8,'ca2cd723490d570739e12e0df3bcd038f45498190861c136d1467c1dd97520b2'),
    (0x11074c,0x1115e8,'1aa7ef0644a56e13f003d2bf3425ee5014946b91c800ca809d6ef42438be2cba'),
    (0x111788,0x111844,'0bcf6d436dd2abccde3267ddd8b6193282aa14415b77b75d6dc7c32416036273'),
    (0x111d2c,0x111f58,'64225daa6fccfc128f79bd20d967d2e3f481e3603f72102b577243cdfc8531fa'),
    (0x112538,0x112a78,'e246639e47a6ba279f2f3443607f56a30c90cd977686808fe8495252db79ec12'),
 ),
 'unit_0005.cpp':(
    (0x116068,0x1162ac,'7c89d4526b4f4533c92a14e9144fb39939b735a14e79e1175991097cb7b60a8d'),
 ),
 'unit_0006.cpp':(
    (0x11bcc8,0x0,'df2f0c31b48fd987c648439dfbf19ce24848db0e4ae1916a292773a510760971'),
 ),
 'unit_0007.cpp':(
    (0x11c000,0x11c518,'386fe01b0bef737834d0e79394b55941aafc949ed2bf26802db90275544ac7cd'),
    (0x11c540,0x11d1ec,'4b1e3b8177fb00c0853d916c081a766ff09f90e62b205817ef039514e5a9ee36'),
    (0x11d270,0x11d728,'066a20b3e6c4574638f8d3e1a3601abc4b7f029be6d5560bfa59da5bc67abcf6'),
 ),
 'unit_0008.cpp':(
    (0x1232ac,0x123408,'58e9ce76cdbec7b24000b5563db1f41099d459f7afc913aa3068fb22f8c76add'),
 ),
 'unit_0013.cpp':(
    (0x14d7f4,0x14db60,'5f00738090392a2ced531533ff1499dd8ecd2c9643b3a99e3b73a99678b620e5'),
    (0x14e0ec,0x14e794,'8af9fd4ddf3b1ee0bb7296fcce69dbf50559f03303ff99ed998cac8dac976490'),
    (0x14edbc,0x14ee60,'3574d5fe029f6034238a87c9045a802e2a1a1e433cd81ed19a71ed32defdbdf3'),
    (0x14ee84,0x14eea0,'5c655a885252a78d2b0557ccf8a7616fe7c49c8fea8935fbd9d53753ae2ce551'),
 ),
 'unit_0032.cpp':(
    (0x1cbdac,0x0,'7ce4261fef09205ab3c60d7cfdd6539f71e64c042704f7acbaea0d7a27a344f9'),
 ),
 'unit_0033.cpp':(
    (0x1cc000,0x1cc1ec,'e32c5915e15dd371e98c862c7b1de5de42b2bf26dd0f0eb56662ba0a9ce77dd8'),
 ),
 'unit_008F.cpp':(
    (0x33d6e0,0x33d9d0,'de69a73bc000f63951551a4543a460e62df2987cfa71d45142e5bf4f3492db4a'),
    (0x33ebf0,0x33ec78,'167819aa963566aced2c28415a9a1056676b8f34b4576074aa26f9e7a6e22006'),
    (0x33efc0,0x33f088,'a518947336625fc3619761c3afc3e58ed1bc6c0b6eca9f21499d50bcb3b4a34e'),
    (0x33f170,0x33f350,'94f9dbc9a1498454e5c6e85925733929bad3f14d2cbcfdf828a4647e871591fd'),
 ),
 'unit_0090.cpp':(
    (0x340360,0x3405d0,'cf18d5e574539b841afba489aa86435283aa85c373137b11dfaf3667ceb9ed34'),
    (0x3409e8,0x341c40,'b2f02ef91a1f97dc5894a7a975b822dd7854a5aaf8eff14d2ea7c05079a80aee'),
    (0x342988,0x342ce0,'f5b78644963ef5ed482a18f66626c132b8741cdfe0f07aee2fe44292f166ee5f'),
 ),
}

# Include the two connecting spans owned by the earlier SDK retirement.
FONT_RANGES=((0x14d7f4,0x14db60),(0x14e0ec,0x14e794),(0x14edbc,0x14eea0),
             (0x340360,0x341c40),(0x342988,0x342ce0))
MATERIAL_RANGES=tuple((first,last) for first,last,_ in SPANS['unit_008F.cpp'])
THREAD_FIRST,THREAD_LAST=0x39efe8,0x39f0d8
THREAD_PIN='a230435323dc7af83ea62af72cbe5233d80ba24d61aed1a466bdf3795882ba06'


def font_address(pc):
    return any(first<=pc<last for first,last in FONT_RANGES)


def material_address(pc):
    return any(first<=pc<last for first,last in MATERIAL_RANGES)


def part(text,first,last):
    start=f'L_{first:08X}:\n'
    if text.count(start)!=1:raise ValueError('retired graphics boundary changed')
    begin=text.index(start)
    if last:
        end=f'L_{last:08X}:\n'
        if text.count(end)!=1:raise ValueError('retired graphics boundary changed')
        finish=text.index(end)
    else:finish=text.rindex('\n}\n\n}')
    return text[begin:finish]


def instrument_unit(name,text,elf):
    if name not in SPANS and name!='unit_00A7.cpp':return text
    if sha256(elf).hexdigest()!=ELF_SHA256:raise ValueError('retired graphics source ELF changed')
    for first,last,pin in SPANS.get(name,()):
        old=part(text,first,last)
        if sha256(old.encode()).hexdigest()!=pin:raise ValueError(f'retired graphics AOT changed: {first:#x}')
        labels=re.findall(r'^L_[0-9A-F]{8}:$',old,re.M)
        native='\n'.join(labels)+'\n    throw std::runtime_error("Unreachable retired graphics author");\n'
        text=text.replace(old,native,1)
    if name=='unit_00A7.cpp':
        old=part(text,THREAD_FIRST,THREAD_LAST)
        if sha256(old.encode()).hexdigest()!=THREAD_PIN:raise ValueError('profiling thread AOT changed')
        native=old
        # Keep the thread, source flags/counters, callbacks, budget and return
        # continuations. Only the obsolete background-color MMIO and its
        # private address temporary disappear; no host callback replaces them.
        for line in (
            '    c.r[18].sd[0] = static_cast<std::int32_t>(0x12000000u);\n',
            '    c.r[18].d[0] = c.r[18].d[0] | 224ull;\n',
            '    st64((c.r[18].w[0]), c.r[2].d[0]);\n',
            'st64((c.r[18].w[0]), 0ull);  ',
        ):
            if native.count(line)!=1:raise ValueError('profiling thread graphics seam changed')
            native=native.replace(line,'',1)
        text=text.replace(old,native,1)
    return '#include <stdexcept>\n'+text


def validate_final(files):
    units={name:value.decode('ascii') if isinstance(value,bytes) else value
           for name,value in files.items() if re.fullmatch(r'unit_[0-9A-F]{4}\.cpp',name)}
    slots={name[:-4]:{int(slot):int(pc,16) for slot,pc in
                    re.findall(r'case (\d+)u: goto L_([0-9A-F]{8});',text)}
           for name,text in units.items()}
    for name,text in units.items():
        source=re.sub(r'^// AT1_SOURCE[^\n]*\n','',text,flags=re.M)
        targets={slots.get(unit,{}).get(int(slot),0) for unit,slot in
                 re.findall(r'\b(unit_[0-9A-F]{4})\(c,\s*(\d+)u',source)}
        targets.update(int(pc,16) for pc in re.findall(r'\bc\.pc\s*=\s*0x([0-9A-Fa-f]+)',source))
        for pc in targets:
            if font_address(pc):raise ValueError(f'retired SDK font still has a source caller: {name}:{pc:#x}')
            if material_address(pc):raise ValueError(f'retired SDK material still has a source caller: {name}:{pc:#x}')
