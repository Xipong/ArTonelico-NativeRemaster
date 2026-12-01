"""Retire the unused SDK graphics component after every live source owner.

The two remaining HiP dependencies are source policies, not render state:
keep the CPU heap/plugin initialization and use the pinned boot alpha
policy for Micro records. Generic SDK DMA used by file-I/O Scratchpad
save/restore (channels 8/9) remains CPU functionality.
"""
from __future__ import annotations
from functools import lru_cache

from collections import deque
from hashlib import sha256
import re
import struct

from instrument_fastboot_units import ELF_SHA256, ELF_SIZE

# Complete composed predecessors: no dormant graphic implementation
# remains behind a runtime condition or a successful no-op.
SPANS = {
    'unit_0001.cpp': (
        (0x10694c, 0x106a0c, 'retired', '05ed51bdc2c573ae2f01b4d99d0262984b61fde7269e15463cc82df4512761be'),
    ),
    'unit_0013.cpp': (
        (0x14ce04, 0x14ce24, 'movie_wait', '4d98937dffe6d51eacec08e63b1f4dd49a8ebd192a69e0bc854e30e6f5b45e49'),
        (0x14ee60, 0x14ee84, 'retired', '93fc032d0735c3eec5441dd03c4f79f37f8c3866efe620694aef3011e8109bed'),
        (0x14ef5c, 0x14efe4, 'model_init', 'f09834a2c25d38bef8bcf7feaa544f75ebe13ffc4bd2fdafafbfc4b47b9f9676'),
        (0x14fd2c, 0x14fda8, 'retired', '31c1d6e21df49d5236d982bd595ff381ae698b2c80e26181804f88e92e42232e'),
    ),
    'unit_0018.cpp': (
        (0x161bc0, 0x161da8, 'retired', 'fcfd325f2d700c0a2b39b1c3078c1cfef3050c8b1b9b3e42c9c1b6f11efc4540'),
    ),
    'unit_0083.cpp': (
        (0x30c354, 0x30c360, 'menu_wait', 'c089a13f6fda2a5f2cb4edbd02742056bfb90b081ee4499dcedab665ce2cf9ef'),
    ),
    'unit_008B.cpp': (
        (0x32d100, 0x32e770, 'retired', 'e12e8817aedbd7f3358682ae422a74042e3133d477d164704e8bae4261413511'),
        (0x32fae0, 0x32fc18, 'retired', 'f2a1781bdcd296c6034c55c5d78b262ef7a53ae29204a701f96af0cde0963565'),
    ),
    'unit_008C.cpp': (
        (0x330100, None, 'retired', '61f1fe950a21a011c81657b4f0910e16807df03fcdafd9bf397ada089cd619ef'),
    ),
    'unit_008D.cpp': (
        (0x3340b8, 0x335e78, 'retired', '16549962969bb93ea09750a986e9926c9026db5650f7f8044d0d89c407ac6b28'),
        (0x335fb8, 0x3360d0, 'model_common', '976ef09711414b4c9352e591de0b6f79de0b247507aab99fffc3fcdded7e1e9c'),
    ),
    'unit_008F.cpp': (
        (0x33dd00, 0x33e018, 'retired', '381e15faa04885f3f7730681cba7070389625f9f7e610f1f3cfd8eb8684caf53'),
        (0x33e018, 0x33e200, 'retired', '2f841b69eaae2b6375817987891b7db6b1830ea32b7587d4f4290b55d69c717c'),
        (0x33e340, 0x33e4c0, 'retired', 'ec9a745ca128295827ee8243d00c592ab81afbee536c885c3fae2d3fc3eaaeba'),
    ),
    'unit_0090.cpp': (
        (0x3405d0, 0x3409e8, 'retired', '3fbc01cf5525f27fe72d49539a01013fb96cda478d0e81fcf79f6e6e0b4819aa'),
    ),
}

# Entry census includes the original callers that have been migrated by
# earlier stages; validate_final rejects any surviving generated call.
CALLERS = {
    0x10694c: (
        0x10cd14,0x10ce8c,0x10de84,0x10df10,0x10dfb0,0x10e080,0x10e134,0x10e1d8,
        0x10e504,0x10e638,0x10e70c,0x10e7e8,0x10e944,0x10ea64,0x10eb54,0x10ebf0,
        0x10eda0,0x10eeb4,0x10eff0,0x10f12c,0x10f3b8,0x10f53c,0x10f6e8,0x10f8b0,
        0x10fb58,0x10fe5c,0x110150,0x110338,0x11052c,0x110790,0x1108f0,0x110b28,
        0x110ecc,0x111048,0x111274,0x1114f8,0x11162c,0x1116fc,0x1117cc,0x111914,
        0x111a3c,0x111c00,0x111e2c,0x111fa4,0x1121b8,0x112360,0x11268c,0x1128bc,
        0x113ffc,0x114660,0x114900,0x114ba4,0x114dec,0x11517c,0x115564,0x115b50,
        0x116198,0x11a01c,0x11bd1c,0x11be90,0x11c178,0x11c5e4,0x11c800,0x11c968,
        0x11cac4,0x11ccbc,0x11ce70,0x11d038,0x11d35c,0x11d578,0x1204a8,0x120698,
        0x120924,0x120be4,0x123108,0x123308,0x12344c,0x12677c,0x126aa8,0x127ef4,
        0x1281f8,0x1285ac,0x12cf6c,0x131150,0x1319b0,0x131a38,0x131c80,0x132970,
        0x134724,0x134788,0x134888,0x134c80,0x135d80,0x135df0,0x135ed0,0x136090,
        0x1361e8,0x1362bc,0x1372a8,0x137398,0x137538,0x137590,0x137858,0x137948,
        0x137bfc,0x137cf4,0x14d458,0x14d554,0x14fd48,0x14fe6c,0x14ff38,0x14ff88,
        0x1504b4,0x150578,0x154de8,0x1556a4,0x1557ac,0x1558e4,0x155a7c,0x155bd4,
        0x155cc8,0x155fe4,0x156308,0x156598,0x1567cc,0x156a28,0x156c80,0x156ea0,
        0x1570cc,0x1572ac,0x1574f0,0x15783c,0x157bf8,0x158058,0x1581c4,0x1584c0,
        0x158640,0x15c250,0x15c994,0x15d098,0x15d75c,0x15def8,0x1624b0,0x162674,
        0x169770,0x16be24,0x179e34,0x17a3ac,0x17a924,0x17ab80,0x17b170,0x17b224,
        0x17b2c0,0x17b384,0x181ba8,0x181c94,0x181ea0,0x181fc8,0x182eb0,0x182f50,
        0x183030,0x1cbe70,0x1cc030,0x1ccd10,0x1cce00,0x1df910,0x2f2ef4,0x3068a4,
        0x306cc0,
    ),
    0x14ee60: (),
    0x14fd2c: (),
    0x161bc0: (),
    0x161c14: (),
    0x32d100: (0x14ef88,),
    0x32d230: (0x336360,0x336368,0x336ed8,0x336ef4,0x338508,0x33b104,0x33b128),
    0x32e538: (0x331348,0x337f38),
    0x3326d8: (0x330914,),
    0x330100: (0x330484,0x3304a4),
    0x330188: (0x330790,),
    0x330588: (0x1063ac,),
    0x330698: (0x1063dc,),
    0x330948: (0x106414,),
    0x3309e8: (0x10641c,),
    0x330a30: (0x106424,),
    0x330e78: (),
    0x331300: (),
    0x3313c8: (0x3307a8,),
    0x335fb8: (0x336300,),
    0x33dd00: (
        0x100900,0x106984,0x106a3c,0x106b20,0x106b9c,0x106c18,0x109be4,0x109e60,
        0x10a1fc,0x10a624,0x10a6ec,0x10a78c,0x10b12c,0x10be10,0x10bf98,0x10c200,
        0x10c218,0x10c2c4,0x10c2dc,0x10ca68,0x10cd3c,0x10ceb4,0x10e32c,0x1317bc,
        0x131960,0x1319d8,0x131a60,0x133ca4,0x13451c,0x1345ac,0x1346d4,0x134730,
        0x134838,0x1351e4,0x14ce1c,0x14d478,0x14d590,0x14fd78,0x14ff58,0x14ffa8,
        0x150048,0x1504d4,0x150598,0x179e54,0x17a3cc,0x17a944,0x17aba0,0x17b190,
        0x30c358,0x3407bc,0x3407f4,0x340958,0x3409ac,
    ),
    0x33e018: (0x109bc8,0x109d54,0x109e44,0x109f48,0x10a1d4,0x10a380,0x10a764,0x10b110,0x10bdfc,0x10bf84,0x10d380,0x1317a0,0x131938,0x133f44),
    0x33e340: (0x109bf0,0x109e6c,0x10a208,0x10a630,0x10a6f8,0x10a798,0x10b138,0x10be1c,0x10bfa4,0x10cd50,0x10cf0c,0x1317c8,0x13196c,0x1319f0,0x131a6c),
    0x3405d0: (),
    0x340670: (0x14ee68,),
    0x340838: (),
}

NS = 'ps2::graphics_sdk_source'


def block(text, first, last):
    marker=f'L_{first:08X}:\n'
    if text.count(marker)!=1:raise ValueError('SDK source start changed')
    a=text.index(marker)
    end=f'L_{last:08X}:\n' if last is not None else '\n}'
    b=text.index(end,a+len(marker))
    return text[a:b]


def exact(text, old, new):
    if text.count(old)!=1:raise ValueError('SDK source seam changed: '+old[:100])
    return text.replace(old,new,1)


def validate_elf(elf):
    # All generated units share the same immutable ELF image in a build.
    _validate_image(bytes(elf))


@lru_cache(maxsize=1)
def _validate_image(elf):
    if len(elf)!=ELF_SIZE or sha256(elf).hexdigest()!=ELF_SHA256:
        raise ValueError('SDK retirement requires the pinned retail ELF')
    callers={target:[] for target in CALLERS}
    pointers={target|alias for target in callers
              for alias in (0,0x20000000,0x30000000,0x80000000,0xa0000000)}
    for offset,(word,) in enumerate(struct.iter_unpack('<I',elf[:len(elf)//4*4])):
        if word in pointers:raise ValueError('SDK source acquired an indirect owner')
        target=(word&0x3ffffff)*4
        if word>>26 in (2,3) and target in callers:callers[target].append(offset*4+0xff000)
    if {target:tuple(sites) for target,sites in callers.items()}!=CALLERS:
        raise ValueError('SDK retirement caller census changed')


def validate_retired_owners(elf,first,last):
    # Every original caller has moved to an authored native boundary. Check
    # interior entries and address construction too: no-direct-JAL alone
    # would miss the game's callback tables.
    high=[deque() for _ in range(32)]
    for pc in range(0x100000,0x3df560,4):
        word=struct.unpack_from('<I',elf,pc-0xff000)[0]
        op,rs,rt=word>>26,(word>>21)&31,(word>>16)&31
        if op in (2,3) and first<(word&0x3ffffff)*4<last:
            raise ValueError('retired graphics owner acquired an interior caller')
        if op==15:high[rt].append((pc,(word&65535)<<16))
        if op in (8,9,13,24,25):
            while high[rs] and high[rs][0][0]<pc-1024:high[rs].popleft()
            low=word&65535
            for _,base in high[rs]:
                value=(base|low) if op==13 else base+(low if low<32768 else low-65536)
                if first<=value&0x1fffffff<last:
                    raise ValueError('retired graphics owner acquired a constructed callback')
    for (word,) in struct.iter_unpack('<I',elf[0x3e6d30-0xff000:0xa7a6b8-0xff000]):
        if first<=word&0x1fffffff<last:
            raise ValueError('retired graphics owner acquired a data pointer')


def instrument_unit(name, text, elf):
    if name not in SPANS:return text
    validate_elf(elf)
    if name=='unit_0001.cpp':validate_retired_owners(elf,0x10694c,0x106a0c)
    if name=='unit_008F.cpp':validate_retired_owners(elf,0x33dd00,0x33e018)
    for first,last,kind,pin in SPANS[name]:
        old=block(text,first,last)
        if sha256(old.encode()).hexdigest()!=pin:
            raise ValueError(f'complete composed SDK source changed at {first:#x}')
        if kind=='retired':
            labels=re.findall(r'^L_([0-9A-F]{8}):$',old,re.M)
            new=''.join(f'L_{label}:\n' for label in labels)
            new+='    throw std::runtime_error("Retired graphics SDK entry");\n'
        elif kind in ('movie_wait','menu_wait'):
            new=exact(old,f'L_{first:08X}:\n',f'L_{first:08X}:\n    {NS}::require_source();\n')
            # This call polled VIF/GIF DMA and VU status only. Movie decode,
            # audio/input callbacks and the menu's frame/vblank calls remain.
            call=next(line for line in new.splitlines(True) if '0x0033DD00u' in line)
            new=exact(new,call,'')
            if kind=='movie_wait':
                new=exact(new,'    c.r[4].d[0] = 0ull + 0ull;\n','')
            else:
                new=f'L_0030C354:\n    {NS}::require_source();\n    c.budget-=3;\n'
        elif kind=='model_init':
            new=exact(old,'L_0014EF5C:\n',f'L_0014EF5C:\n    {NS}::require_source();\n')
            # Retain the real CPU arena and HiP plugin registration. Only
            # the second allocation, used solely for graphics lists, goes.
            packet_init=block(new,0x14ef7c,0x14ef90)
            new=exact(new,packet_init,'L_0014EF7C:\n    c.budget-=5;\n    goto L_0014EF90;\n')
        elif kind=='model_common':
            new=exact(old,'L_00335FB8:\n',f'L_00335FB8:\n    {NS}::require_source();\n')
            call=next(line for line in new.splitlines(True) if '0x00330DD8u' in line)
            new=exact(new,call,'    c.r[16].d[0]=c.r[4].d[0];\n')
            new=exact(new,'    c.r[7].d[0] = c.r[2].d[0] + 0ull;\n','')
            alpha='''    c.r[2].d[0] = ld64((c.r[7].w[0] + 56u));
    c.r[2].d[0] = c.r[2].d[0] >> 5;
    c.r[2].d[0] = c.r[2].d[0] & 1ull;
    c.r[2].d[0] = c.r[2].d[0] << 32;
    c.r[2].d[0] = static_cast<std::uint64_t>(c.r[2].sd[0] >> 32);
'''
            new=exact(new,alpha,'    c.r[2].d[0]=(ps2::graphics_boot_source::model_attributes()>>5)&1u;\n')
            new=exact(new,'    c.r[2].d[0] = ld64((c.r[7].w[0] + 56u));\n',
                      '    c.r[2].d[0]=ps2::graphics_boot_source::model_attributes();\n')
        else:raise ValueError('unknown native SDK owner')
        text=exact(text,old,new)
    header='#include "at1_graphics_sdk_source.hpp"\n' if name in ('unit_0013.cpp','unit_0083.cpp','unit_008D.cpp') else '#include <stdexcept>\n'
    return header+text


def validate_final(files):
    """Prove no compiled source author can enter the removed SDK component.

    Parse generated dispatch slots as well as ordinary calls: SDK sibling
    calls and tail calls need not carry an explicit target PC on their line.
    This runs after all source modules, so a newly retained caller fails the
    complete stage instead of reaching a successful compatibility shim.
    """
    units={name:value.decode('ascii') if isinstance(value,bytes) else value
           for name,value in files.items() if re.fullmatch(r'unit_[0-9A-F]{4}\.cpp',name)}
    slots={}
    retired=set()
    for name,text in units.items():
        slots[name[:-4]]={int(slot):int(pc,16) for slot,pc in
                         re.findall(r'case (\d+)u: goto L_([0-9A-F]{8});',text)}
        for first,last,kind,_ in SPANS.get(name,()):
            if kind=='retired':retired.update(int(pc,16) for pc in
                re.findall(r'^L_([0-9A-F]{8}):$',block(text,first,last),re.M))
    surviving=[]
    for name,text in units.items():
        source=re.sub(r'^// AT1_SOURCE[^\n]*\n','',text,flags=re.M)
        for target,entry in re.findall(r'\b(unit_[0-9A-F]{4})\(c,\s*(\d+)u',source):
            pc=slots.get(target,{}).get(int(entry))
            if pc in retired:surviving.append((name,pc))
    if surviving:
        detail=', '.join(f'{name}->{pc:#x}' for name,pc in sorted(set(surviving)))
        raise ValueError('live source calls a retired SDK entry: '+detail)

