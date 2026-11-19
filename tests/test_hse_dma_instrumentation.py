import os,sys,hashlib,ast
from pathlib import Path
import pytest
ROOT=Path(__file__).resolve().parents[1]
sys.path.insert(0,str(ROOT/'tools'))
import instrument_hse_dma_units as dma
import instrument_hse_owner_units as owner

def test_composed_source():
    if not os.environ.get('AT1_ELF') or not os.environ.get('AT1_SYSTEM_MENU_GENERATED'):pytest.skip('private pinned source/ELF required')
    from game_source_bindings import ElfImage
    image=ElfImage(Path(os.environ['AT1_ELF']).read_bytes())
    for name in dma.OWNERS:
        original=(Path(os.environ['AT1_SYSTEM_MENU_GENERATED'])/name).read_text()
        before=owner.instrument(original,name) if name in owner.SPANS else original
        changed=dma.instrument(before,name)
        assert dma.inverse(changed,name)==before
        with pytest.raises(ValueError):dma.instrument(changed,name)
        if name in dma.SPANS:
            a,b,_,digest=dma.SPANS[name];assert hashlib.sha256(image.read(a,b-a)).hexdigest()==digest
            with pytest.raises(ValueError):dma.instrument(before.replace(f'L_{a:08X}:\n',f'L_{a:08X}:\n // drift\n'),name)
        if name in owner.SPANS:assert owner.inverse(dma.inverse(changed,name),name)==original

@pytest.mark.parametrize('sprite_capture', [False, True])
def test_exact_field_marker_predecessor_preserves_hse_routing(sprite_capture):
    import instrument_widescreen_units as wide
    from instrument_scene_units import instrument_sprite_capture

    private = Path(os.environ.get('AT1_PRIVATE_ROOT', '/home/xipong/agent-work-main/builds/ArTonelicoNative/private'))
    generated = private / 'generated/retail-2f0a3fe2-text-ascii'
    if not generated.is_dir():
        pytest.skip('requires private exact-retail AOT; no game data downloads')
    name = 'unit_0009.cpp'
    files = {n: (generated / n).read_bytes() for n in wide.COMPOSITION_UNITS}
    transformed, _ = wide.composition_transform(files, apply=True)

    def predecessor(source):
        if sprite_capture:
            source = instrument_sprite_capture(source, name)
        return owner.instrument(source, name)

    raw = predecessor(files[name].decode())
    wide_input = predecessor(transformed[name].decode())
    standalone = dma.instrument(raw, name)
    composed = dma.instrument(wide_input, name)
    assert dma.inverse(standalone, name) == raw
    assert dma.inverse(composed, name) == wide_input

    unwrapped = composed.replace(wide.INCLUDE, '', 1)
    for offset, reg in ((64, 14), (96, 15)):
        value = f'c.r[{reg}].w[0]'
        call = f'ps2::at1_widescreen::session().field_marker_x(c, {value})'
        store = f'    st32((c.r[12].w[0] + {offset}u), {value});\n'
        observed = wide.observed_store(store, call)
        assert unwrapped.count(observed) == 1
        unwrapped = unwrapped.replace(observed, store, 1)
    assert unwrapped == standalone

    for drift in (
        wide_input.replace(wide.INCLUDE, '', 1),
        wide_input.replace('field_marker_x(c, c.r[14]', 'field_marker_x(c, c.r[13]', 1),
        wide_input.replace('    (void)ps2::at1_widescreen::session().field_marker_x(c, c.r[15].w[0]);\n', '', 1),
        wide_input.replace('L_00126790:\n', 'L_00126790:\n    // unrelated append-span drift\n', 1),
    ):
        assert drift != wide_input
        with pytest.raises(ValueError):
            dma.instrument(drift, name)

def test_delivery():
    for name in ('resource_profile.py','package_port.py','build_windows.py','instrument_resource_units.py'):
        s=(ROOT/'tools'/name).read_text();ast.parse(s)
        assert 'hse_dma' in s
    for name in ('resource_profile.py','package_port.py','build_windows.py'):
        s=(ROOT/'tools'/name).read_text();assert 'at1_hse_dma_hooks.hpp' in s and 'at1_hse_provisional_ranges.hpp' in s
    source=(ROOT/'upstream/runtime/runtime/src/dmac.cpp').read_text()
    assert source.count('at1_hse_dma_hooks::observe_dma(')==1
    case=source[source.index('    case 2: {'):source.index('    case 9:',source.index('    case 2: {'))]
    assert case.index('at1_hse_dma_hooks::observe_dma')<case.index('gif::transfer_native')
    assert '(g_ch[2].chcr&0xdu)==1u,ee::live::has_loaded_libraries()' in case
