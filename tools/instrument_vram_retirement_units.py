"""Remove the physical VRAM allocator after source image/surface ownership."""
from hashlib import sha256
import re

from resource_profile import load_profile, validate_elf

# Complete source bodies, including unused diagnostics. The original boot and
# pool-release bodies are retired by the boot stage; all other source callers
# must have migrated before this final component can pass validate_final.
SPANS = {
    'unit_0000.cpp': ((0x100940,0x101a50,'13a5f91ef407f42c1f2d08486d02273943f173b27a52c5c53f465dab9024f884'),),
    'unit_0014.cpp': ((0x150948,0x1509d0,'4997d45a1f422a4bc7a262985d349d2477c0a3ed62d813c07e6b7b81958615ef'),),
    'unit_008B.cpp': ((0x32fc18,0,'305f71546374e7b087d5465e5193e1a283c57c13628c74eb59ada169d9dd19e4'),),
    'unit_008C.cpp': ((0x330000,0x330100,'7bac9959b55f2accc9ce08313de72e5f1d92ace84492446b8674a634c237734e'),),
}
CALLERS = {
    'unit_0001.cpp': ((0x107b5c,0x107b64,2,'48881e528669f60a3745c628dd09ec836a70b61aa14250e5d175269cece56782'),),
    'unit_0014.cpp': (
        (0x1527d0,0x1527d8,2,'71983862d16a97cb8c0f9806edd4d17cb24742448706b768058a98c93187916d'),
        (0x152b7c,0x152b84,2,'39ecb5eefbb43fcf5b49b6ba42042ce621e0633deef6dbaf824ae50ea7e75952'),
        (0x1537e4,0x15380c,10,'c462554ca9e7a26cf3720811bdacdf994539bfe103d1c2fd297fd6c8e8c8d5ec'),
    ),
    'unit_0015.cpp': ((0x154138,0x154140,2,'4daab53e32f32ba517e7f2f85f347a33f535b9bd3336dae0ef365e4680cd10a7'),),
    'unit_0020.cpp': ((0x183d30,0x183d38,2,'5b37cb68f6deea8e47573dab07af98e9d7eac99f6a4f9a13f9bf3879063bba8c'),),
    'unit_0073.cpp': (
        (0x2ce754,0x2ce78c,14,'096c400815e22d141e3ab9294e94899b9a99ad19efade973374e2078021add4f'),
        (0x2cecc8,0x2cecd0,2,'12d05413bf5086fab5b6a5f1dd4d58c3d9c9e5fed81fe4cbf7746a3839b95af4'),
    ),
}


def part(text, first, last):
    a=f'L_{first:08X}:\n'
    if text.count(a)!=1:raise ValueError('VRAM retirement source boundary changed')
    if last:
        b=f'L_{last:08X}:\n'
        if text.count(b)!=1:raise ValueError('VRAM retirement source end changed')
        end=text.index(b)
    else:end=text.rindex('\n}\n\n}')
    return text[text.index(a):end]


def instrument_unit(name,text,elf):
    if name not in SPANS and name not in CALLERS:return text
    validate_elf(elf,load_profile())
    for first,last,pin in SPANS.get(name,()):
        old=part(text,first,last)
        if sha256(old.encode()).hexdigest()!=pin:raise ValueError(f'VRAM allocator AOT changed: {first:#x}')
        labels=re.findall(r'^L_[0-9A-F]{8}:$',old,re.M)
        text=text.replace(old,'\n'.join(labels)+'\n    throw std::runtime_error("Retired physical VRAM allocator");\n',1)
    for first,last,budget,pin in CALLERS.get(name,()):
        old=part(text,first,last)
        if sha256(old.encode()).hexdigest()!=pin:raise ValueError(f'VRAM allocator caller AOT changed: {first:#x}')
        lines=old.splitlines(True)
        calls=[line for line in lines if 'if (depth < kMaxDepth)' in line]
        if len(calls)!=1 or not any(pc in calls[0] for pc in ('0x0010063Cu','0x00150948u','0x001509D0u','0x00101660u')):
            raise ValueError('VRAM retirement caller dispatch changed')
        changed=old.replace(calls[0],'',1).replace(f'    c.budget -= {budget};\n',
            f'    c.budget -= {budget-2};\n' if budget>2 else '',1)
        changed=changed.replace(f'L_{first:08X}:\n',
            f'L_{first:08X}:\n    ps2::resource_lifecycle_source::authenticate();\n',1)
        text=text.replace(old,changed,1)
    return '#include "at1_resource_lifecycle_source.hpp"\n'+text


def validate_final(files):
    units={name:value.decode('ascii') if isinstance(value,bytes) else value for name,value in files.items()
           if re.fullmatch(r'unit_[0-9A-F]{4}\.cpp',name)}
    slots={name[:-4]:{int(slot):int(pc,16) for slot,pc in re.findall(
        r'case (\d+)u: goto L_([0-9A-F]{8});',text)} for name,text in units.items()}
    retired=lambda pc:(0x10063c<=pc<0x101a50 or 0x150948<=pc<0x150a08 or 0x32fc18<=pc<0x330100)
    bad=[]
    for name,text in units.items():
        for unit,entry in re.findall(r'\b(unit_[0-9A-F]{4})\(c,\s*(\d+)u',text):
            pc=slots.get(unit,{}).get(int(entry),0)
            if retired(pc):bad.append((name,pc))
    if bad:raise ValueError('live source calls a retired VRAM owner: '+', '.join(
        f'{name}->{pc:#x}' for name,pc in sorted(set(bad))))
