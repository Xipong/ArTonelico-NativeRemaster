"""Source texture-manager publication against its exact retail authors."""
import os
from pathlib import Path
import re
import shlex
import subprocess
import sys

import pytest

ROOT=Path(__file__).resolve().parents[3]


def test_native_texture_manager(tmp_path):
    raw=Path(os.environ.get('AT1_GENERATED',''))
    elf=Path(os.environ.get('AT1_ELF',str(ROOT/'game-data/boot.elf')))
    if not (raw/'unit_0003.cpp').is_file() or not elf.is_file():
        pytest.skip('requires exact retail ELF and raw AOT')
    sys.path.insert(0,str(ROOT/'tools'))
    import instrument_effect_asset_units as effects
    import instrument_texture_lifecycle_units as lifecycle
    effects.authenticate_elf(elf.read_bytes())
    units={u:(raw/f'unit_{u}.cpp').read_text() for u in ('0002','0003','008F')}
    native=effects.instrument_tim2_manager(units['0003'])
    life={u:effects.instrument_tim2_lifetimes(units[u],f'unit_{u}.cpp') for u in ('0002','0003')}
    life={u:lifecycle.instrument_unit(f'unit_{u}.cpp',text,elf.read_bytes()) for u,text in life.items()}
    # Pin failures belong to the cold transform, not every image publication.
    with pytest.raises(ValueError,match='complete body drift'):
        effects.instrument_tim2_manager(units['0003'].replace('c.r[13].d[0] << 32;', 'c.r[13].d[0] << 31;',1))

    def wrap(name,text,lo,hi):
        source=effects.body(text,lo,hi)
        labels=re.findall(r'^L_([0-9A-F]{8}):$',source,re.M)
        source=re.sub(r'unit_(\w+)\(c, (\d+)u, depth \+ 1u\)',r'callee(c,0x\1,\2,depth+1)',source)
        source=re.sub(r'if \(t - 0x0033C000u.*?return dispatch\(c, 0u, depth\);',
                      'pc=t; goto dispatch_pc;',source)
        return (f'void {name}(ps2::Cpu &c,unsigned pc,unsigned depth=0) {{\n'
                'dispatch_pc:\nswitch(pc) {'+''.join(f'case 0x{pc}:goto L_{pc};' for pc in labels)+
                'default:std::abort();}\n'+source+'\n}\n')

    oracle=wrap('retail_manager',units['0003'],0x10CBD4,0x10CF40)
    oracle+=wrap('native_manager',native,0x10CBD4,0x10CF40)
    oracle+=wrap('retail_residency',units['0003'],0x10C808,0x10C8A0)
    oracle+=wrap('retail_setup',units['008F'],0x33E018,0x33E200)
    oracle+=wrap('native_retire',life['0003'],0x10C8D4,0x10C9E4)
    for name,u,lo,hi in [('reinitialize','0002',0x10A7C8,0x10A804),
                         ('release','0003',0x10D0B0,0x10D148),
                         ('reset','0003',0x10C5D8,0x10C638)]:
        oracle+=wrap('retail_'+name,units[u],lo,hi)
        oracle+=wrap('native_'+name,life[u],lo,hi)
    (tmp_path/'texture_manager_oracle.inc').write_text(oracle)
    out=tmp_path/'native-texture-manager'
    subprocess.run(shlex.split(os.environ.get('CXX','clang++'))+[
        '-std=c++20','-mavx2','-O1','-g','-fsanitize=address,undefined','-fno-sanitize-recover=all',
        '-I'+str(ROOT/'upstream/runtime/runtime/include'),'-I'+str(tmp_path),
        str(Path(__file__).with_name('native_texture_manager_cpu.cpp')),'-o',str(out)],check=True,timeout=120)
    subprocess.run([str(out),str(elf)],check=True,timeout=45)
