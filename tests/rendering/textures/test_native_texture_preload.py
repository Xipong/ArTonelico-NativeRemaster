"""Execute the pinned preload author and native publication with the same inputs."""
import pytest

from native_compilation_fixture import assert_raw_mutations_rejected, planned_sources
from native_fixture_build import run_native
from rendering.textures.texture_oracle import ENGINE, author, author_pair, build_texture_probe, texture_inputs
from aot_stage import source_block_with_newline as body


@pytest.fixture(scope='module')
def preload(tmp_path_factory):
    raw, elf, units = texture_inputs('0002', '0003')
    out=tmp_path_factory.mktemp('native-texture-preload')
    native=planned_sources(raw, elf, ('authored_effect',), output=out)['unit_0002.cpp']
    original=body(units['0002'],0x10A720,0x10A7C8)
    mutations = [
        units['0002'].replace('c.r[18].d[0] & 1ull','c.r[18].d[0] & 3ull',1),
        units['0002'].replace(original,original.replace('c.r[4].w[0] + 208u','c.r[4].w[0] + 224u',1),1),
    ]
    assert all(changed != units['0002'] for changed in mutations)
    assert_raw_mutations_rejected(out, [('unit_0002.cpp', changed.encode()) for changed in mutations], raw=raw, elf=elf)

    (out / 'texture_preload_oracle.inc').write_text(
        author_pair(body, 'preload', units['0002'], native, 0x10A534, 0x10A720)
        + author(body, 'retail_residency', units['0003'], 0x10C808, 0x10C8A0)
        + author(body, 'retail_setup', units['008F'], 0x33E018, 0x33E200)
        + author_pair(body, 'normalize', units['0002'], native, 0x10A720, 0x10A7C8))
    binary = build_texture_probe(out / 'texture-preload', 'texture_preload',
                                 includes=('native', ENGINE, out))
    return binary, elf


@pytest.mark.parametrize('case',['payloads','readiness','order','guards','normalize'])
def test_native_preload_matches_source(preload,case):
    run_native(*preload, case, timeout=45, expect=(f'PASS {case}',))
