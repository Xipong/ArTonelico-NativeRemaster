"""Execute original and native effect surfaces from identical source records."""
import os
from pathlib import Path
import re
import shlex
import subprocess
import sys

import pytest

ROOT=Path(__file__).resolve().parents[3]
sys.path.insert(0,str(ROOT/'tools'))
import instrument_authored_effect_units as effects
from native_compilation_fixture import planned_sources
from aot_stage import source_block_with_newline as body


def test_effect_surface_source(tmp_path):
    elf=os.environ.get('AT1_ELF');generated=os.environ.get('AT1_GENERATED')
    if not elf or not generated:pytest.skip('requires retail ELF and original generated AOT')
    raw=Path(generated);image=Path(elf).read_bytes()
    originals={name:(raw/name).read_text() for name in ('unit_0004.cpp','unit_001E.cpp','unit_001F.cpp','unit_008F.cpp')}
    geometry=planned_sources(raw, Path(elf), ('screen',), output=tmp_path)
    native={name:(geometry[name] if name=='unit_0004.cpp' else
                  effects.graph_unit(name,source) if name in ('unit_001E.cpp','unit_001F.cpp') else source)
            for name,source in originals.items()}
    parts=[]
    entries={int(slot):int(pc,16) for slot,pc in re.findall(r'case (\d+)u: goto L_([0-9A-F]{8});',originals['unit_001F.cpp'])}
    def function(label,block,entry):
        block=re.sub(r'if \(depth < kMaxDepth\) unit_\w+\(c, \d+u, depth \+ 1u\); else \{ c.pc = (0x[0-9A-F]+u); return; \}',
                     r'callee(c,\1);',block)
        block=re.sub(r'\[\[clang::musttail\]\] return unit_001F\(c, (\d+)u, depth\);',
                     lambda match:f'goto L_{entries[int(match[1])]:08X};',block)
        targets=re.findall(r'^L_([0-9A-F]{8}):$',block,re.M)
        dispatch='switch(c.r[15].w[0]){'+''.join(f'case 0x{pc}u:goto L_{pc};' for pc in targets)+\
            'default:throw std::runtime_error("unexpected source surface switch target");}'
        block=re.sub(r'\{ const std::uint32_t t = c.r\[15\].w\[0\];[^\n]*return dispatch\(c, 0u, depth\); \}',dispatch,block)
        return f'void {label}(Cpu &c) {{goto L_{entry:08X};\n'+block+'}\n'
    for kind,tree in (('oracle',originals),('native',native)):
        for lo,hi,label in ((0x1119f0,0x111b00,'rectangle'),(0x111f58,0x1120b8,'strip'),(0x1122a8,0x112538,'indexed')):
            parts.append(function(kind+'_'+label,body(tree['unit_0004.cpp'],lo,hi),lo))
        for lo,hi,label in ((0x17b1dc,0x17b348,'clear'),(0x17b348,0x17b454,'restore'),
                            (0x17b454,0x17b6cc,'plain'),(0x17b6cc,0x17bb2c,'rotated'),(0x17bb2c,0x17bf44,'vertical')):
            parts.append(function(kind+'_'+label,body(tree['unit_001E.cpp'],lo,hi),lo))
        for lo,hi,label in ((0x1799b0,0x179ea0,'single_owner'),(0x179ea0,0x17a418,'offset_owner'),
                            (0x17a990,0x17abd8,'external_owner'),(0x17abd8,0x17b1dc,'layer_owner')):
            parts.append(function(kind+'_'+label,body(tree['unit_001E.cpp'],lo,hi),lo))
        head=tree['unit_001E.cpp'];start=head.index('\nL_0017BF44:')
        block=head[start:head.rindex('\n}\n\n}')]+body(tree['unit_001F.cpp'],0x17c000,0x17c35c)
        parts.append(function(kind+'_horizontal',block,0x17bf44))
    for lo,hi,label in ((0x33d6e0,0x33d8c8,'setup'),(0x33d8c8,0x33d9d0,'fill')):
        parts.append(function('oracle_'+label,body(originals['unit_008F.cpp'],lo,hi),lo))
    (tmp_path/'effect_surface_aot.inc').write_text('\n'.join(parts))
    binary=tmp_path/'effect-surface-source'
    result=subprocess.run([*shlex.split(os.environ.get('CXX','g++')),'-std=c++20','-O1','-w',
        '-ffunction-sections','-fdata-sections','-Wl,--gc-sections',
        '-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie',
        '-I'+str(ROOT/'native'),'-I'+str(ROOT/'upstream/runtime/runtime/include'),
        '-I'+str(ROOT/'upstream/runtime/engine/include'),'-I'+str(tmp_path),
        str(Path(__file__).with_name('effect_surface_source_cpu.cpp')),'-o',str(binary)],
        capture_output=True,text=True,timeout=180)
    assert result.returncode==0,result.stdout+result.stderr
    result=subprocess.run([str(binary),elf],capture_output=True,text=True,timeout=90,
        env=dict(os.environ,ASAN_OPTIONS='detect_leaks=0:halt_on_error=1'))
    assert result.returncode==0,result.stdout+result.stderr
    assert 'PASS source surfaces' in result.stdout
