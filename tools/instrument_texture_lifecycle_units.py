"""Remove physical texture placement and retain the authored image lifetimes.

The complete 10B248..10C5D8 mutation/readback family has no external direct
or constructed code references. Its only pointer table (94AFA4..94B058) is
read at 10C084 inside that same closure; the 10C000 value at 3EE728 is an
asset-size field. The pinned ELF binds this full direct/data/indirect census.
10C8D4 remains a live source lifetime: it retires the native descriptor owner.
"""
from hashlib import sha256
import re
from instrument_retired_graphics_units import part

ELF_SHA256='2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15'
SPANS={
    'unit_0002.cpp': (
        (0x10b248,0x0,'dead','e36a9fda3e1ca79ecb51bcf654ea1cd4b5ae53bc11835c0ce962a893193afb72'),
    ),
    'unit_0003.cpp': (
        (0x10c000,0x10c5d8,'dead','90429fffc476ca078711ae41b2e4bd2298d018c5573e7502681ca9d5f5770db5'),
        (0x10c5d8,0x10c638,'reset','df9e044320afd9229a1f2fb80696a02dc09960e95117c1fd0799ba3c76ddaf23'),
        (0x10c7a0,0x10c8d4,'dead','1a6d294b23e3dfc1ce5d5ef15d80f85824ef7d5256200e58081e748db68c7cf8'),
        (0x10c8d4,0x10c9e4,'retire','eb846009d7b3fb0f6f60ddaed7e170434f1eca8127848047df05636bacaa9098'),
        (0x10c9e4,0x10ca18,'dead','bb72e5de68ac7188a6883d26df0c4c4596383e7c644dba174da36172775510b9'),
        (0x10cbb8,0x10cbc0,'loaded','58025cfed10f0769cc2475dae0b98dfd30cbdab7a5a0b370f7904cbe27f93004'),
        (0x10cf40,0x10d0b0,'dead','edec047dda18ef6e692accc58afb0b198f56213b0b95d298b9ec8d74b45faf4e'),
        (0x10d148,0x10d1ec,'dead','039c318d39657ed582d578d2fcf31bd54714a4330871afa78f62c587a27ae109'),
    ),
    'unit_0004.cpp': (
        (0x113c28,0x113c30,'loaded','d6898a8179446ccbaf7025c39444e6018aed3585b75e58235e69dbe8d60b166a'),
        (0x113e68,0x113e98,'palette','04d67945ecc40d1495f439f3bb095ca4f56b39d005937fdac69616b4173061ef'),
    ),
    'unit_0020.cpp': (
        (0x183cf4,0x183cfc,'forget_placement','b4945de77becfe242cd0f0a4e9633b17b90582125319cc08c659769044f9063a'),
    ),
    'unit_0027.cpp': (
        (0x19ee3c,0x19ee48,'loaded','441452501736a41aa6236f63f88a95098da15262c050bde56617d3f5a3d5c742'),
    ),
}
RETIRED=((0x10b248,0x10c5d8),(0x10c7a0,0x10c8d4),(0x10c9e4,0x10ca18),
         (0x10cf40,0x10d0b0),(0x10d148,0x10d1ec))


def instrument_unit(name,text,elf):
    if name not in SPANS:return text
    if sha256(elf).hexdigest()!=ELF_SHA256:raise ValueError('texture lifecycle source ELF changed')
    for first,last,kind,pin in SPANS[name]:
        old=part(text,first,last)
        witness=old
        if kind=='reset':
            witness=witness.replace('    ps2::at1_texture_manager::retire(c, 0);\n','')
            witness=witness.replace('    ps2::at1_native_effect_assets::session().reset();\n','')
        if sha256(witness.encode()).hexdigest()!=pin:
            raise ValueError(f'texture lifecycle AOT changed: {first:#x}')
        labels=re.findall(r'^L_[0-9A-F]{8}:$',old,re.M)
        if kind=='dead':
            replacement='\n'.join(labels)+'\n    throw std::runtime_error("Unreachable retired texture placement author");\n'
        elif kind=='reset':
            prefix=old[:old.index('L_0010C5F8:')]
            prefix=prefix.replace('L_0010C5D8:\n','L_0010C5D8:\n    ps2::at1_texture_manager::require_manager_source();\n')
            replacement=prefix+('L_0010C5F8:\n'
                '    c.r[31].d[0]=ld64(c.r[29].w[0]);\n'
                '    c.budget-=3;set32(c.r[29],c.r[29].w[0]+16u);c.pc=c.r[31].w[0];return;\n'
                'L_0010C610:\n    throw std::runtime_error("Retired texture placement initialization");\n')
        elif kind=='retire':
            replacement=labels[0]+'\n'
            replacement+=('    ps2::at1_texture_manager::require_manager_source();\n'
                '    ps2::at1_texture_manager::retire(c,ps2::at1_texture_manager::indexed_descriptor(c.r[4].w[0]));\n'
                '    c.budget-=12;c.pc=c.r[31].w[0];return;\n')
            replacement+='\n'.join(labels[1:])+'\n    throw std::runtime_error("Retired texture placement release");\n'
        elif kind=='palette':
            store='st16((c.r[12].w[0] + 304u), static_cast<std::uint16_t>(c.r[5].w[0]));'
            if old.count(store)!=2:raise ValueError('texture palette selector changed')
            replacement=old.replace(store,
                'ps2::at1_texture_manager::select_palette(c.r[12].w[0], static_cast<std::uint16_t>(c.r[5].w[0]));')
        else:
            replacement=labels[0]+'\n'
            if kind=='loaded':replacement+='    set32(c.r[2],1);\n'
            replacement+=f'    c.budget-={3 if first==0x19ee3c else 2};goto L_{last:08X};\n'
        text=text.replace(old,replacement,1)
    if name=='unit_0003.cpp':
        # The source release calls 10C8D4 before freeing RAM. That native
        # lifetime now replaces the previous late observer at 10D12C.
        text=text.replace('    ps2::at1_texture_manager::retire(c, c.r[16].w[0]);\n','')
    return '#include "at1_texture_manager.hpp"\n'+text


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
        targets.update(int(pc,16) for pc in re.findall(r'c\.pc\s*=\s*0x([0-9A-F]{8})u',source))
        for pc in targets:
            if any(first<=pc<last for first,last in RETIRED):
                raise ValueError(f'retired texture placement still has a source caller: {name}:{pc:#x}')
