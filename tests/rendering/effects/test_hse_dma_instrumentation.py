
import sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[2]))

import os,sys,hashlib,ast
import pytest
ROOT=Path(__file__).resolve().parents[3]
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
def test_unmodified_field_marker_predecessor_preserves_hse_routing(sprite_capture):
    import instrument_widescreen_units as wide
    from instrument_scene_units import instrument_sprite_capture

    private = Path(os.environ.get('AT1_PRIVATE_ROOT', '/home/xipong/agent-work-main/builds/ArTonelicoNative/private'))
    generated = private / 'generated/retail-2f0a3fe2-text-ascii'
    if not generated.is_dir():
        pytest.skip('requires private exact-retail AOT; no game data downloads')
    name = 'unit_0009.cpp'
    files = {n: (generated / n).read_bytes() for n in wide.COMPOSITION_UNITS}
    transformed, _ = wide.composition_transform(files, apply=True)
    assert name not in transformed

    original = (generated / name).read_text()
    if sprite_capture:
        original = instrument_sprite_capture(original, name)
    before = owner.instrument(original, name)
    changed = dma.instrument(before, name)
    assert dma.inverse(changed, name) == before
    assert wide.INCLUDE not in changed
    for offset, reg in ((64, 14), (96, 15)):
        store = f'    st32((c.r[12].w[0] + {offset}u), c.r[{reg}].w[0]);\n'
        assert changed.count(store) == before.count(store) > 0
    with pytest.raises(ValueError, match='source body drift'):
        dma.instrument(before.replace('L_00126790:\n', 'L_00126790:\n    // append-span drift\n', 1), name)


def test_append_span_does_not_accept_added_legacy_observers(monkeypatch):
    name = 'unit_0009.cpp'
    lo, hi, _, elf_hash = dma.SPANS[name]
    raw = '    st32((c.r[12].w[0] + 64u), c.r[14].w[0]);\n'
    monkeypatch.setitem(dma.SPANS, name, (lo, hi, hashlib.sha256(raw.encode()).hexdigest(), elf_hash))
    dma.validate_body(raw, name)
    with pytest.raises(ValueError, match='source body drift'):
        dma.validate_body(raw + '    (void)ps2::at1_widescreen::session().field_marker_x(c, c.r[14].w[0]);\n', name)


def test_delivery():
    for name in ('resource_profile.py','package_port.py','build_windows.py','instrument_resource_units.py'):
        s=(ROOT/'tools'/name).read_text();ast.parse(s)
        assert 'hse_dma' in s
    from native_header_delivery import check_resource_header
    for header in ('at1_hse_dma_hooks.hpp', 'at1_hse_provisional_ranges.hpp'):
        check_resource_header(header)
    source=(ROOT/'upstream/runtime/runtime/src/dmac.cpp').read_text()
    assert source.count('at1_hse_dma_hooks::observe_dma(')==1
    case=source[source.index('    case 2: {'):source.index('    case 9:',source.index('    case 2: {'))]
    assert case.index('at1_hse_dma_hooks::observe_dma')<case.index('gif::transfer_native')
    assert '(g_ch[2].chcr&0xdu)==1u,false' in case
