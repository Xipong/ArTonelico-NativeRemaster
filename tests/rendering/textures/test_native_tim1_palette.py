"""Private five-atlas source parity. No texture/palette bytes are published."""

import sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[2]))

import hashlib
import re
import os
import subprocess
import pytest
from test_native_animation_timing import ROOT, source_unit, PakReader, root_files, ar, asset_registry, resource_profile


def test_real_tim1_owned_palette(tmp_path):
    inputs=[os.environ.get(k) for k in ('AT1_ELF','AT1_SYSTEM_MENU_GENERATED','AT1_ANIMATION_PAK')]
    if not all(inputs):pytest.skip('requires private pinned ELF, original AOT and disc.at1pak')
    elf,generated,pak_path=map(Path,inputs);data=elf.read_bytes();profile=resource_profile.load_profile();resource_profile.validate_elf(data,profile)
    pak=PakReader(pak_path)
    try:
        assert pak.logical_bytes==3783163904 and pak.source_sha256=='e35baa27f64b60f05e9abb532b89fce19aedc1a3466c0d5329c77359bcc8cb0e'
        files=root_files(pak);at,n,d=files['SLPS_256.04'];assert not d and pak.read(at,n)==data
        base,size,d=files['RPK.BIN'];assert not d
        roots=ar.read_elf_index(data,size)
        rows=[x for x in asset_registry.fp_tables(data,roots,profile) if x[1].name=='fpack/B01.fp'];assert len(rows)==1
        _,root,_,_,members=rows[0];packed=pak.read(base+root.sector*2048,root.size)
        assert hashlib.sha256(packed).hexdigest()=='8c302ac759073311d8482500670dbe7de5d2b523aa7bd8d9677a310e1b13e8a2'
        paths=[]
        for m in members:
            if m.name.endswith('.tim.lzr'):
                decoded=ar.decompress_lzr(packed[m.sector*2048:m.sector*2048+m.size],maximum_size=1<<20)
                p=tmp_path/Path(m.name).name.removesuffix('.lzr');p.write_bytes(decoded);paths.append(p)
        assert sorted(p.name for p in paths)==[f'b01_{i:02d}.tim' for i in range(1,6)]
    finally:pak.close()
    prefix=(ROOT/'tests/native_animation_timing.cpp').read_text().split('#include "animation_consumers.hpp"')[0]
    body=source_unit(generated/'unit_0002.cpp','0002',0x109798,0x1098a4,'2120ba1761e7291c3a0a380e981f0d187f9c8409690d72070fa10499209969af')
    padding=source_unit(generated/'unit_0002.cpp','0002',0x108e58,0x109180,'5fe8cb1bae6f6e4edf5d5680e55a0ebdb8e9c6967531b9d1500a0453ea45bc10').replace('void unit_0002(', 'void pad_pixels(')
    dimensions=source_unit(generated/'unit_0002.cpp','0002',0x109f70,0x10a064,'53eb147bf0b9242c6ecaa5f22f9d9017c23b9cc2f36e534df05464028bd26964').replace('void unit_0002(', 'void dimensions(')
    image=source_unit(generated/'unit_0002.cpp','0002',0x10a234,0x10a3a8,'d94795d1088244d821f154d54fbef1381a5ff07e7f60a52f7e662f49287d9ba1').replace('void unit_0002(', 'void image_state(')
    raw=(generated/'unit_008F.cpp').read_text()
    transfer=source_unit(generated/'unit_008F.cpp','008F',0x33e018,0x33e200,'2f841b69eaae2b6375817987891b7db6b1830ea32b7587d4f4290b55d69c717c')
    cases=[(n,int(addr,16)) for n,addr in re.findall(r'case (\d+)u: goto L_([0-9A-F]{8});',raw) if 0x33e018<=int(addr,16)<0x33e200]
    table='inline const auto entries_008F=[] { std::array<unsigned,4096> r{};'+''.join(f'r[{(addr-0x33c000)//4}]={n};' for n,addr in cases)+'return r;}();\n'
    transfer=transfer.replace('{switch(entry){','{dispatch_entry:switch(entry){',1)
    prefix+='namespace ps2 {void st128(unsigned a,const Reg128&v){store(a,v);}}\n#include <array>\n'
    boundaries='void dispatch(Cpu&,unsigned,unsigned){throw std::runtime_error("unexpected transfer dispatch");}void unit_0091(Cpu&,unsigned,unsigned){throw std::runtime_error("transfer too large");}\n'
    forward='void unit_0002(Cpu&,unsigned,unsigned);void unit_008F(Cpu&,unsigned,unsigned);void call(Cpu&,unsigned,unsigned){throw std::runtime_error("unsupported color callback");}\n'
    wrapper='void unit_0002(Cpu&c,unsigned e,unsigned d){if(e==167)palette(c,e,d);else if(e==220||e==222)dimensions(c,e,d);else throw std::runtime_error("unsupported image dependency");}\n'
    body=body.replace('void unit_0002(', 'void palette(')
    cpp=tmp_path/'palette.cpp';cpp.write_text(prefix+'namespace gen {\n'+table+boundaries+forward+body+padding+dimensions+image+wrapper+transfer+'}\n'+(ROOT/'tests/rendering/textures/native_tim1_palette.cpp').read_text());exe=tmp_path/'palette'
    subprocess.run([os.environ.get('CXX','g++'),'-std=c++20','-O1','-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie','-I'+str(ROOT/'native'),'-I'+str(ROOT/'upstream/runtime/runtime/include'),'-I'+str(ROOT/'upstream/runtime/host'),str(cpp),'-o',str(exe)],check=True)
    for p in paths:subprocess.run([str(exe),str(p),str(elf)],check=True,env={**os.environ,'ASAN_OPTIONS':'detect_leaks=0'})
