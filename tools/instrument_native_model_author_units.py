"""Bind native HiP ownership to the original loader and completed Shape CALL."""
from argparse import ArgumentParser
from hashlib import sha256
import json
from pathlib import Path
import shutil

from instrument_native_model_author import ANCHOR, ELF_SHA

RESULT = 'at1-native_model_author-instrumentation.json'
FORMAT = 'at1-source-hip-author-v2'
INCLUDE = '#include "at1_native_model_ingress.hpp"\n'
PINS = {
    'unit_0000.cpp': ((0x1003c0,0x1003f8,'676f4cdcb5cd6571c9d0129131e4e4f800c5fcd78eb09c4ca01a6f3af4a06cbd'),),
    'unit_0013.cpp': (
        (0x14efe4,0x14f000,'690305bcba5a9a136859fa5c90c6a32ec79d2e952e53684fbddedbb917157139'),
        (0x14f0d4,0x14f104,'0b00b8c3e6c3e3216d2229563b79685903a0a92fec323ad61b3635c368b130c1'),
        (0x14f4a0,0x14f4bc,'3f413f98f01cd22cda330d66b504aa894565910db3290c47203b5db02b97ef3f'),
        (0x14fcac,0x14fccc,'cacc77592c6a501099d5588298e952189f7f5b49b71011269f87884f3d5d6ba6'),
        (0x14fda8,0x14fdd4,'249e2b96cbbf52e373bbd56dd45c37fcf1a775ebca408927c54be1cdd04d6c96'),
    ),
    'unit_008D.cpp': (
        (0x337da0,0x337dc4,'4d666445972de5246ccfab7db0b27c25362f5b3cb37b5d219b6273eca59170f6'),
        (0x337e84,0x337e98,'ba7546894efc70360c61e8448eb00b9c213ce8c3db69dab9a6c2153c058b477a'),
        (0x337f2c,0x337f60,'3c507895b01bd1eb8f10d43a587ed5c7b72643aee4f6ff834746c8d43a2090ca'),
    ),
}
SITES = {
    'unit_0000.cpp': {0x1003c0:'freed'},
    'unit_0013.cpp': {0x14efe4:'retire',0x14f0d4:'loaded',0x14f0e0:'relocated',0x14f4a0:'ready',
                      0x14fcac:'begin',0x14fcb4:'end',0x14fda8:'retire'},
    'unit_008D.cpp': {0x337da0:'shape_begin',None:'pre_vif',0x337f40:'shape_end'},
}
PRIOR = {0x14efe4:'reset_begin',0x14f0d4:'loaded',0x14f4a0:'ready',0x14fda8:'retire',0x1003c0:'freed'}


def digest(value):
    return sha256(value).hexdigest()


def label(pc):
    return f'L_{pc:08X}:\n'


def transform(name, source):
    text = source.decode('ascii')
    if 'at1_native_model_ingress' in text:
        raise ValueError('HiP author hook already present')
    for lo, hi, pin in PINS[name]:
        valid = text[text.index(label(lo)):text.index(label(hi))]
        for pc, call in PRIOR.items():
            anchor = label(pc)
            prior = f'    ps2::at1_model_resource_hooks::{call}(c);\n'
            valid = valid.replace(anchor+prior,anchor,1)
        if digest(valid.encode('ascii'))!=pin:
            raise ValueError(f'HiP author predecessor drift: {name}:{lo:08x}')
    for pc, call in SITES[name].items():
        hook=f'    ps2::at1_native_model_ingress::{call}(c);\n'
        anchor=ANCHOR if pc is None else label(pc)
        if text.count(anchor)!=1:
            raise ValueError(f'HiP author anchor drift: {name}:{call}')
        text=text.replace(anchor,hook+anchor if pc is None else anchor+hook,1)
    return (INCLUDE+text).encode('ascii')


def plan(source, elf):
    if digest(elf.read_bytes())!=ELF_SHA:
        raise ValueError('HiP author ELF drift')
    files={}
    for name in PINS:
        p=source/name
        if p.is_symlink() or not p.is_file():
            raise ValueError('HiP author predecessor missing: '+name)
        before=p.read_bytes()
        files[name]=(before,transform(name,before))
    return {'format':FORMAT,'elf_sha256':ELF_SHA,'units':{
        n:{'before':digest(b),'after':digest(a)} for n,(b,a) in files.items()}},files


def main():
    parser=ArgumentParser(description=__doc__)
    parser.add_argument('action',choices=['snapshot','apply'])
    for field in ('input','elf','binding'):
        parser.add_argument('--'+field,type=Path,required=True)
    parser.add_argument('--output',type=Path)
    a=parser.parse_args()
    receipt,files=plan(a.input,a.elf)
    if a.action=='snapshot':
        with a.binding.open('x') as f: json.dump(receipt,f,sort_keys=True)
    else:
        if not a.output or json.loads(a.binding.read_text())!=receipt:
            raise ValueError('HiP author input binding drift')
        members=list(a.input.iterdir())
        if any(p.is_symlink() or not p.is_file() or p.name==RESULT for p in members):
            raise ValueError('invalid HiP author predecessor inventory')
        a.output.mkdir()
        for p in members:
            dst=a.output/p.name
            if p.name in files: dst.write_bytes(files[p.name][1])
            else: shutil.copy2(p,dst)
        shutil.copy2(a.binding,a.output/RESULT)


if __name__=='__main__': main()
