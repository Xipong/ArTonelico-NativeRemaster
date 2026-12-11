"""Execute the complete animation/projector and its sorted strip leaf."""
from pathlib import Path

import pytest
from native_compilation_fixture import planned_sources

from retail_render_probe import build_probe, check_case, dispatch_body, load_stage, retail_inputs

ROOT=Path(__file__).resolve().parents[3]


@pytest.fixture(scope='module')
def strips(tmp_path_factory):
    raw, elf = retail_inputs()
    folder=tmp_path_factory.mktemp('animated-strip')
    stage = load_stage('instrument_animated_strip_units')
    sources={name:(Path(raw)/f'unit_{name:04X}.cpp').read_text() for name in (0x1a,0xb,0x90)}
    planned=planned_sources(raw,elf,('texture_readiness',))
    changed=stage.instrument_unit('unit_001A.cpp',planned['unit_001A.cpp'],Path(elf).read_bytes())
    functions={kind:''.join(stage.block(text,a,b) for a,b,*_ in stage.SPANS)
               for kind,text in (('raw',sources[0x1a]),('native',changed))}
    first=sources[0xb].index('L_0012CB38:\n');last=sources[0xb].index('c.pc = t; return; }',first)+len('c.pc = t; return; }')
    functions['helpers']=sources[0xb][first:last]+'\n'+stage.block(sources[0xb],0x12dfec,0x12e1f8)+stage.block(sources[0xb],0x12ec9c,0x12ed1c)
    functions['rotations']=stage.block(sources[0x90],0x341f68,0x342200)
    assert 'vu::' not in functions['native'] and 'c.vu0' not in functions['native']
    lines=[]
    for kind,body in functions.items():
        lines += dispatch_body(kind, body, 'animated source')
    (folder/'animated_strip_oracle.inc').write_text('\n'.join(lines)+'\n')
    cop=(ROOT/'upstream/runtime/runtime/src/cop.cpp').read_text()
    (folder/'animated_strip_cop.inc').write_text('namespace ps2 { unsigned g_vi24{};\n'+
        cop[cop.index('std::uint32_t cfc2('):cop.index('bool vu0_busy(')]+'\n}\n')
    binary=folder/'animated-strip'
    return build_probe(binary, elf, Path(__file__).with_name('native_animated_strip_cpu.cpp'), timeout=180)


@pytest.mark.parametrize('case',['geometry','retained','resources','suspend','guards','rotations','temporal','update','spawn'])
def test_native_animated_strip(strips,case):
    check_case(strips, case, timeout=60)
