"""Execute the pinned preload author and native publication with the same inputs."""
import os
from pathlib import Path
import shlex
import subprocess
import sys

import pytest
from native_compilation_fixture import assert_raw_mutations_rejected

from retail_render_probe import texture_pc_function

ROOT=Path(__file__).resolve().parents[3]


@pytest.fixture(scope='module')
def preload(tmp_path_factory):
    raw=Path(os.environ.get('AT1_GENERATED',''))
    elf=Path(os.environ.get('AT1_ELF',str(ROOT/'game-data/boot.elf')))
    if not (raw/'unit_0002.cpp').is_file() or not elf.is_file():
        pytest.skip('requires exact retail ELF and raw AOT')
    sys.path.insert(0,str(ROOT/'tools'))
    import instrument_effect_asset_units as effects
    data=elf.read_bytes()
    effects.authenticate_elf(data)
    units={u:(raw/f'unit_{u}.cpp').read_text() for u in ('0002','0003','008F')}
    native=effects.instrument_tim2_submit(units['0002'],data)
    native=effects.instrument_tim2_normalize(native)
    out=tmp_path_factory.mktemp('native-texture-preload')
    original=effects.body(units['0002'],0x10A720,0x10A7C8)
    mutations = [
        units['0002'].replace('c.r[18].d[0] & 1ull','c.r[18].d[0] & 3ull',1),
        units['0002'].replace(original,original.replace('c.r[4].w[0] + 208u','c.r[4].w[0] + 224u',1),1),
    ]
    assert all(changed != units['0002'] for changed in mutations)
    assert_raw_mutations_rejected(out, [('unit_0002.cpp', changed.encode()) for changed in mutations], raw=raw, elf=elf)

    def wrap(name, text, lo, hi):
        return '\n'.join(texture_pc_function(name, effects.body(text, lo, hi), 'std::abort();')) + '\n'

    (out/'preload_binding.inc').write_text(effects.upload_prefix(data))
    (out/'texture_preload_oracle.inc').write_text(
        wrap('retail_preload',units['0002'],0x10A534,0x10A720)+
        wrap('native_preload',native,0x10A534,0x10A720)+
        wrap('retail_residency',units['0003'],0x10C808,0x10C8A0)+
        wrap('retail_setup',units['008F'],0x33E018,0x33E200)+
        wrap('retail_normalize',units['0002'],0x10A720,0x10A7C8)+
        wrap('native_normalize',native,0x10A720,0x10A7C8))
    binary=out/'texture-preload'
    subprocess.run([*shlex.split(os.environ.get('CXX','clang++')),
        '-std=c++20','-O1','-g','-fsanitize=address,undefined','-fno-sanitize-recover=all',
        '-I'+str(ROOT/'upstream/runtime/runtime/include'),'-I'+str(out),
        str(Path(__file__).with_name('native_texture_preload_cpu.cpp')),'-o',str(binary)],
        check=True,timeout=120)
    return binary,elf


@pytest.mark.parametrize('case',['payloads','readiness','order','guards','normalize'])
def test_native_preload_matches_source(preload,case):
    binary,elf=preload
    result=subprocess.run([binary,elf,case],capture_output=True,text=True,timeout=45)
    assert result.returncode==0 and f'PASS {case}' in result.stdout,result.stdout+result.stderr
