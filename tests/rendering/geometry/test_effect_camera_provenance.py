"""The complete retail writer census closes inherited camera authority."""
from collections import Counter
import re

from native_compilation_fixture import compilation
from retail_render_probe import load_stage, retail_inputs


def test_retail_projector_writes_preserve_values_and_retire_authority():
    raw,elf=retail_inputs()
    owner=load_stage('instrument_effect_camera_units')
    data=elf.read_bytes();totals=Counter()
    for path in raw.glob('unit_*.cpp'):
        source=path.read_text();writes=owner.WRITE.findall(source)
        if not writes:continue
        translated=owner.instrument_unit(path.name,source,data)
        assert owner.WRITE.findall(translated)==writes
        totals['writes']+=len(writes)
        totals['bound']+=translated.count('effect_camera::loaded(')
        totals['retired']+=translated.count('effect_camera::invalidate(')
        # A matrix read or accumulator operation must not erase authority.
        assert not re.search(r'effect_camera::invalidate\(c\); vu::(?:mulabc|maddabc)',translated)
    # 341 loads, 22 lane-writing macro instructions and one micro invocation.
    # 74 complete context loads share one binding operation. Two complete
    # opaque loads share one retirement each; other writes retire individually.
    assert totals==Counter(writes=364,bound=74,retired=62)


def test_final_product_connects_native_authors_and_scoped_camera_producers():
    product=compilation()
    units={name:value.decode('ascii') for name,value in product.files.items() if name.endswith('.cpp')}
    projected=load_stage('instrument_projected_units')
    for name,spans in projected.SPANS.items():
        for first,last,owner in spans:
            if owner:
                body=projected.block(units[name],first,last)
                assert 'vu::' not in body
                assert 'unit_0016(c, 25u' not in body
    producer=projected.block(units['unit_0030.cpp'],0x1c2210,0x1c2428)
    assert 'projected_source::prepare_camera(c,c.r[17].w[0]);' in producer
    assert 'vu::' not in producer
    assert sum(value.count('effect_camera::loaded(') for value in units.values())>=50
    # Native floor and field-loader replacements also overwrite projector
    # lanes; their entry hooks must retire any prior effect camera.
    for value in units.values():
        for method in ('field_camera::load_floor_basis','at1_qmap_atlas::prepare_field_world_camera'):
            for match in re.finditer(r'ps2::'+method+r'\(c\);',value):
                assert value[:match.start()].endswith('ps2::effect_camera::invalidate(c); ')
