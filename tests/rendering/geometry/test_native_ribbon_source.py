"""Compare the live animated ribbon's complete retail and native AOT bodies."""
from native_compilation_fixture import planned_sources
from rendering.geometry.geometry_probe import retail_cases
from retail_render_probe import dispatch_body, load_stage


def oracle(raw, elf, folder):
    stage = load_stage('instrument_screen_ribbon_units')
    source=(raw/'unit_007C.cpp').read_text()
    planned=planned_sources(raw,elf,('texture_readiness',))
    native=stage.instrument_unit('unit_007C.cpp',planned['unit_007C.cpp'],elf.read_bytes())
    native_body = stage.block(native)
    assert 'vu::' not in native_body and 'c.vu0' not in native_body
    for kind, text, body in (('raw', source, stage.block(source)), ('native_aot', native, native_body)):
        yield from dispatch_body(kind, stage.source_block(text, *stage.LIFETIME) + body, 'ribbon')
    helper=(raw/'unit_0090.cpp').read_text()
    yield from dispatch_body('identity_helper',stage.source_block(helper,0x341f68,0x341f90),'ribbon identity')
    leaf=(raw/'unit_0004.cpp').read_text()
    screen=planned_sources(raw,elf,('screen',))
    for name,text in (('raw_cap',leaf),('native_cap',screen['unit_0004.cpp'])):
        yield from dispatch_body(name,stage.source_block(text,0x111b00,0x111d2c),'ribbon cap')


probe, test_native_ribbon_source = retail_cases(
    'ribbon_source', ('geometry', 'resources', 'suspend', 'guards', 'temporal', 'lifetime', 'caps', 'camera-cache'),
    oracle, timeout=180, case_timeout=60, include='ribbon',
)
