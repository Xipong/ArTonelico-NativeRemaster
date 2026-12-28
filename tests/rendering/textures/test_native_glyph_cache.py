"""Pinned glyph uploads and both retail consumers through native resource IDs."""
import pytest

from native_compilation_fixture import assert_raw_mutations_rejected
from native_fixture_build import run_native
from rendering.textures.texture_oracle import RUNTIME, author, author_pair, build_texture_probe, texture_inputs
from retail_render_probe import load_stage


@pytest.fixture(scope='module')
def glyph_cache(tmp_path_factory):
    raw, elf, units = texture_inputs('000C', '000B')
    glyph = load_stage('instrument_glyph_cache_units')
    data=elf.read_bytes()
    native={u:glyph.instrument_unit(f'unit_{u}.cpp',units[u],data) for u in ('000B','000C')}
    mutations = []
    for u,lo,hi in (('000C',0x131708,0x131a8c),('000C',0x131c2c,0x131f14),
                    ('000B',0x12cd90,0x12d158)):
        block=glyph.body(units[u],lo,hi)
        changed=units[u].replace(block,block.replace('c.budget -=','c.budget +=',1),1)
        assert changed != units[u]
        mutations.append((f'unit_{u}.cpp', changed.encode()))
    out=tmp_path_factory.mktemp('native-glyph-cache')
    assert_raw_mutations_rejected(out, mutations, raw=raw, elf=elf)

    oracle=''
    for name,u,lo,hi in (
        ('uploads','000C',0x131708,0x131a8c),('text','000C',0x131c2c,0x131f14),
        ('record','000B',0x12cd90,0x12d158),('record_draw','000B',0x12de10,0x12de80),
        ('text_draw','000C',0x13233c,0x132510)):
        oracle += author_pair(glyph.body, name, units[u], native[u], lo, hi)
    oracle += author(glyph.body, 'retail_setup', units['008F'], 0x33e018, 0x33e200)
    (out/'glyph_oracle.inc').write_text(oracle)
    cop=(RUNTIME.parent / 'core/runtime/src/cop.cpp').read_text()
    (out/'glyph_cop.inc').write_text('namespace ps2 { unsigned g_vi24{};\n'+
        cop[cop.index('std::uint32_t cfc2('):cop.index('bool vu0_busy(')]+'\n}\n')
    binary = build_texture_probe(out / 'glyph-cache', 'glyph_cache', no_pie=True,
                                 includes=('native', RUNTIME / 'src/render/gpu', out))
    return binary, elf


@pytest.mark.parametrize('case',['constructors','updates','yield','guards','lifetime'])
def test_native_glyph_source(glyph_cache,case):
    run_native(*glyph_cache, case, timeout=45, expect=(f'PASS {case}',),
               environment={'ASAN_OPTIONS': 'detect_leaks=0:halt_on_error=1'})
