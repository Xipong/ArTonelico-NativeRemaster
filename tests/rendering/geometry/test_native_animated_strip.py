"""Execute the complete animation/projector and its sorted strip leaf."""
from native_compilation_fixture import planned_sources
from rendering.geometry.geometry_probe import retail_cases
from retail_render_probe import dispatch_body, load_stage
from native_fixture_build import ROOT


def oracle(raw, elf, folder):
    stage = load_stage('instrument_animated_strip_units')
    sources={name:(raw/f'unit_{name:04X}.cpp').read_text() for name in (0x1a,0xb,0x90)}
    planned=planned_sources(raw,elf,('texture_readiness',))
    changed=stage.instrument_unit('unit_001A.cpp',planned['unit_001A.cpp'],elf.read_bytes())
    functions={kind:''.join(stage.block(text,a,b) for a,b,*_ in stage.SPANS)
               for kind,text in (('raw',sources[0x1a]),('native',changed))}
    helper = sources[0xb]
    first = helper.index('L_0012CB38:\n')
    end = 'c.pc = t; return; }'
    last = helper.index(end, first) + len(end)
    functions['helpers'] = (helper[first:last] + '\n' + stage.block(helper, 0x12dfec, 0x12e1f8)
                            + stage.block(helper, 0x12ec9c, 0x12ed1c))
    functions['rotations'] = stage.block(sources[0x90], 0x341f68, 0x342200)
    assert 'vu::' not in functions['native'] and 'c.vu0' not in functions['native']
    for kind,body in functions.items():
        yield from dispatch_body(kind, body, 'animated source')
    cop=(ROOT/'upstream/runtime/runtime/src/cop.cpp').read_text()
    (folder/'animated_strip_cop.inc').write_text('namespace ps2 { unsigned g_vi24{};\n'+
        cop[cop.index('std::uint32_t cfc2('):cop.index('bool vu0_busy(')]+'\n}\n')


probe, test_native_animated_strip = retail_cases(
    'animated_strip', ('geometry', 'retained', 'resources', 'suspend', 'guards', 'rotations', 'temporal', 'camera_owner', 'update', 'spawn'),
    oracle, timeout=180, case_timeout=60,
)
