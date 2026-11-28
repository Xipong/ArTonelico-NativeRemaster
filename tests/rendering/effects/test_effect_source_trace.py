"""Private retail AOT source probe: real authors and writer; no live GPU or game."""
import os
from pathlib import Path
import re
import subprocess
import sys

import pytest

ROOT = Path(__file__).resolve().parents[3]
RUNTIME = ROOT / 'upstream/runtime/runtime/include'
ENGINE = ROOT / 'upstream/runtime/engine'
sys.path.insert(0, str(ROOT/'tools'))
from instrument_effect_source_units import authenticate_elf, transform_unit


def test_effect_source_trace(tmp_path):
    elf_path, unit_path = (os.environ.get(name, '') for name in ('AT1_ELF', 'AT1_SYSTEM_MENU_GENERATED'))
    if not elf_path or not unit_path:
        pytest.skip('requires private verified JP ELF and generated AOT')
    elf, units = Path(elf_path), Path(unit_path)
    authenticate_elf(elf.read_bytes())

    def source(unit):
        return transform_unit(unit, (units/unit).read_bytes()).decode('ascii')

    def body(text, lo, hi):
        return text[text.index('\n'+lo+':\n')+1:text.index('\n'+hi+':\n')+1]

    def sliced(unit, slots, block):
        original = source(unit)
        assert all(f'case {slot}u: goto {label};' in original for slot, label in slots)
        cases = ''.join(f'case {slot}: goto {label};' for slot,label in slots)
        dispatch_label = 'dispatch_entry:' if 'goto dispatch_entry;' in block else ''
        return (f'void {unit[:-4]}(Cpu& c,unsigned entry,unsigned depth){{{dispatch_label}switch(entry){{{cases}default: std::abort();}}\n'
                + block + 'std::abort();}\n')

    e, f, writer, hse_writer = map(source, ('unit_001E.cpp','unit_001F.cpp','unit_0004.cpp','unit_0009.cpp'))
    projected = source('unit_0016.cpp')
    producer=(units/'unit_0015.cpp').read_text('ascii')
    # The projected author straddles two generated units and a VU helper.
    assert 'case 258u: goto L_00157FC8;' in producer
    projection_entry=producer[producer.index('\nL_00157FC8:\n')+1:producer.rindex('\n}\n\n}')+1]
    (tmp_path/'effect_source_slices.inc').write_text(''.join([
        sliced('unit_0004.cpp', [(127,'L_001119F0')], body(writer,'L_001119F0','L_00111B00')),
        sliced('unit_001F.cpp', [(1,'L_0017C000'), (2,'L_0017C044')], body(f,'L_0017C000','L_0017C35C')),
        sliced('unit_001E.cpp', [(210,'L_001799B0'), (229,'L_00179D5C'), (315,'L_0017ABD8'), (342,'L_0017B1DC'), (347,'L_0017B348'),
                                 (351,'L_0017B454'), (354,'L_0017B6CC'), (365,'L_0017BB2C'), (374,'L_0017BF44')],
               body(e,'L_001799B0','L_00179EA0')+e[e.index('\nL_0017ABD8:\n')+1:e.rindex('\n}\n\n}')+1]),
        'void unit_0015(Cpu& c,unsigned entry,unsigned depth){assert(entry==258);\n'+projection_entry+'}\n',
        sliced('unit_0016.cpp', [(1,'L_00158000'), (25,'L_0015873C')], body(projected,'L_00158000','L_0015811C')+
               body(projected,'L_0015873C','L_0015884C')),
        # Execute the authentic HSE selection/prologue. Atlas upload, material
        # setup and the HSE raster writer are beyond this CPU probe's boundary.
        sliced('unit_0009.cpp', [(146,'L_00126328')], body(hse_writer,'L_00126328','L_00126410')
              + 'L_00126410:\nL_00126EDC:\nL_00126EE0:\nL_00126EE4:\n'
                'for (unsigned i=16;i<=23;++i) c.r[i].d[0]=ld64(c.r[29].w[0]+48+8*(i-16));\n'
                'c.r[30].d[0]=ld64(c.r[29].w[0]+112); c.r[31].d[0]=ld64(c.r[29].w[0]+120);\n'
                'set32(c.r[29],c.r[29].w[0]+144); c.pc=c.r[31].w[0]; return;\n'),
    ]))
    with pytest.raises(ValueError, match='AOT input drift'):
        transform_unit('unit_001E.cpp', (units/'unit_001E.cpp').read_bytes()+b'\n')
    binary = tmp_path/'effect_source_trace_cpu'
    subprocess.run([os.environ.get('AT1_EFFECT_TRACE_CXX',os.environ.get('CXX','clang++')), '-std=c++20', '-O1', '-ffp-contract=off',
                    '-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-I'+str(RUNTIME), '-I'+str(tmp_path),
                    '-I'+str(ROOT/'native'), '-I'+str(ENGINE/'include'),
                    str(ROOT/'tests/rendering/effects/effect_source_trace_cpu.cpp'),
                    str(ENGINE/'effect_wave.cpp'), '-o', str(binary)], check=True)
    def run(value):
        result = subprocess.run([str(binary),str(elf)], text=True, capture_output=True, timeout=20,
                                env={**os.environ,'AT1_EFFECT_SOURCE_TRACE':value})
        assert result.returncode == 0, result.stdout + result.stderr
        return result
    disabled = run('102:102')
    assert disabled.stderr == ''
    traced = run('100:105')
    assert traced.stdout == disabled.stdout
    witnesses = traced.stdout.splitlines()
    lines = traced.stderr.splitlines()
    assert len(lines)==10 and len(witnesses)==6
    for axis in range(2):
        wrapper, wave, *geometry = lines[axis*5:axis*5+5]
        n = axis+1
        assert re.search(rf'kind=wrapper ee=101 id={n} .*count=1 ',wrapper)
        assert re.search(rf'kind=wave ee=101 id={n} wave={n} axis={axis} .*params=0,5,4 size=16,8 ',wave)
        for i, row in enumerate(geometry):
            original = witnesses[axis*3+i].split(' xy=',1)[1]
            assert f'kind=vertices ee=101 id={n} wave={n} ordinal={i} ' in row
            assert 'projected=0 culled=0' in row
            assert row.endswith(' xy='+original)
    for bad in ('100:99','1:257','1:1:1'):
        assert run(bad).stderr==''
    result = subprocess.run([str(binary), str(elf), 'typed'], text=True, capture_output=True,
                            timeout=20, env={**os.environ,'AT1_EFFECT_SOURCE_TRACE':''})
    assert result.returncode==0, result.stdout+result.stderr
    assert result.stderr==''
