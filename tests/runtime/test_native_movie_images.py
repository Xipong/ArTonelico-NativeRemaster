"""Execute retail and migrated movie authors against immutable native resources."""
import os
from pathlib import Path
import re
import shlex
import subprocess
import sys

import pytest

ROOT=Path(__file__).resolve().parents[2]


@pytest.fixture(scope='module')
def movie_source(tmp_path_factory):
    aot=Path(os.environ.get('AT1_GENERATED',os.environ.get('AT1_FMV_AOT','')))
    elf=Path(os.environ.get('AT1_ELF',str(ROOT/'game-data/boot.elf')))
    if not (aot/'unit_0013.cpp').is_file() or not elf.is_file():
        pytest.skip('requires retail ELF and original AOT')
    sys.path.insert(0,str(ROOT/'tools'))
    import instrument_fmv_units as fmv
    import instrument_glyph_cache_units as glyph
    import instrument_screen_ui_units as screen
    from instrument_effect_asset_units import body
    units={n:(aot/f'unit_{n}.cpp').read_text() for n in ('0013','0004','0090','0002','0003','0020')}
    data=elf.read_bytes()
    import instrument_text_units as text
    import instrument_fastboot_units as boot
    import instrument_widescreen_units as wide
    stages = tmp_path_factory.mktemp('movie-aot')
    text.instrument(aot, stages/'text', elf, text.snapshot(aot, elf))
    boot.instrument(stages/'text', stages/'boot', elf)
    inputs = {name:(stages/'boot'/name).read_bytes() for name in wide.COMPOSITION_UNITS}
    scene, _ = wide.composition_transform(inputs, apply=True)
    native = fmv.transform_unit(scene[fmv.UNIT]).decode()
    sprite=screen.instrument_unit('unit_0004.cpp',glyph.instrument_unit('unit_0004.cpp',units['0004'],data),data)
    def wrap(name,text,lo,hi):
        value=body(text,lo,hi)
        labels=re.findall(r'^L_([0-9A-F]{8}):$',value,re.M)
        value=re.sub(r'unit_(\w+)\(c, (\d+)u, depth \+ 1u\)',r'callee(c,0x\1,\2,depth+1)',value)
        return (f'void {name}(ps2::Cpu &c,unsigned pc,unsigned depth=0) {{\n'
                'switch(pc){'+''.join(f'case 0x{pc}:goto L_{pc};' for pc in labels)+
                'default:std::abort();}\n'+value+'\nstd::abort();}\n')
    oracle=''
    for name,text,lo,hi in (
        ('retail_lifecycle',units['0013'],0x14cc18,0x14cfe4),
        ('native_lifecycle',native,0x14cc18,0x14cfe4),
        ('retail_dimensions',units['0002'],0x109f70,0x10a064),
        ('retail_descriptor',units['0003'],0x10d288,0x10d3b4),
        ('retail_texture',units['0020'],0x182cb8,0x182e68),
        ('retail_movie',units['0013'],0x14d078,0x14d5d8),
        ('native_movie',native,0x14d078,0x14d5d8),
        ('retail_sprite',units['0004'],0x111844,0x1119f0),
        ('native_sprite',sprite,0x111844,0x1119f0),
        ('retail_builder',units['0090'],0x342988,0x342ce0)):
        oracle+=wrap(name,text,lo,hi)
    builder={int(entry):int(pc,16) for entry,pc in re.findall(r'case (\d+)u: goto L_([0-9A-F]{8});',units['0090'])
             if 0x342988<=int(pc,16)<0x342ce0}
    oracle+='unsigned builder_pc(unsigned entry){switch(entry){'+''.join(
        f'case {entry}:return 0x{pc:x};' for entry,pc in builder.items())+'default:std::abort();}}\n'
    out=tmp_path_factory.mktemp('native-movie-images')
    (out/'movie_source.inc').write_text(oracle)
    binary=out/'movie-source'
    result=subprocess.run([*shlex.split(os.environ.get('CXX','clang++')),
        '-std=c++20','-O1','-g','-ffunction-sections','-fdata-sections','-Wl,--gc-sections','-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie',
        '-I'+str(ROOT/'upstream/runtime/engine/include'),
        '-I'+str(ROOT/'upstream/runtime/runtime/include'),'-I'+str(ROOT/'native'),
        '-I'+str(ROOT/'upstream/runtime/runtime/src/render/gpu'),'-I'+str(out),
        str(Path(__file__).with_name('native_movie_images.cpp')),str(ROOT/'native/at1_widescreen.cpp'),str(ROOT/'native/at1_fastboot.cpp'),'-o',str(binary)],
        capture_output=True,text=True,timeout=120)
    assert result.returncode==0,result.stdout+result.stderr
    return binary,elf


@pytest.mark.parametrize('case',['ordinary','alternate','geometry','boundaries','lifetime','yield','restore','guards','subtitle','lifecycle','deferred-pixels'])
def test_source_movie_images(movie_source,case):
    binary,elf=movie_source
    result=subprocess.run([binary,elf,case],capture_output=True,text=True,timeout=45,
        env=dict(os.environ,ASAN_OPTIONS='detect_leaks=0:halt_on_error=1'))
    assert result.returncode==0 and f'PASS {case}' in result.stdout,result.stdout+result.stderr
