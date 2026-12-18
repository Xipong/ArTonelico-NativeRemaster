"""Source texture-manager publication against its exact retail authors."""
from native_compilation_fixture import planned_sources
from native_fixture_build import run_native
from rendering.textures.texture_oracle import ENGINE, author, author_pair, build_texture_probe, texture_inputs
from aot_stage import source_block_with_newline as body


def test_native_texture_manager(tmp_path):
    raw, elf, units = texture_inputs('0003', '0002')
    decoded = planned_sources(raw, elf, ('authored_effect', 'screen'))
    life={u:decoded[f'unit_{u}.cpp'] for u in ('0002','0003')}

    oracle = author_pair(body, 'manager', units['0003'], life['0003'], 0x10CBD4, 0x10CF40)
    oracle += author(body, 'retail_residency', units['0003'], 0x10C808, 0x10C8A0)
    oracle += author(body, 'retail_setup', units['008F'], 0x33E018, 0x33E200)
    oracle += author(body, 'native_retire', life['0003'], 0x10C8D4, 0x10C9E4)
    for name,u,lo,hi in [('reinitialize','0002',0x10A7C8,0x10A804),
                         ('release','0003',0x10D0B0,0x10D148),
                         ('reset','0003',0x10C5D8,0x10C638)]:
        oracle += author_pair(body, name, units[u], life[u], lo, hi)
    (tmp_path / 'texture_manager_oracle.inc').write_text(oracle)
    binary = build_texture_probe(
        tmp_path / 'native-texture-manager', 'texture_manager', includes=(tmp_path, 'native', ENGINE),
        flags=('-mavx2',), sources=('upstream/runtime/runtime/src/at1_native_effect_assets.cpp',))
    run_native(binary, elf, timeout=45)
