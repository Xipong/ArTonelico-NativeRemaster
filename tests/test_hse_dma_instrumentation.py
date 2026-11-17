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
