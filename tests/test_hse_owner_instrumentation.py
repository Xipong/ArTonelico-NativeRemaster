import os,sys,hashlib,ast
from pathlib import Path
import pytest
ROOT=Path(__file__).resolve().parents[1]
sys.path.insert(0,str(ROOT/'tools'))
import instrument_hse_owner_units as hooks

def test_actual_instrumentation():
    generated=os.environ.get('AT1_SYSTEM_MENU_GENERATED');elf=os.environ.get('AT1_ELF')
    if not generated or not elf:pytest.skip('requires pinned private source/ELF')
    data=Path(elf).read_bytes()
    assert hashlib.sha256(data).hexdigest()=='2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15'
    from game_source_bindings import ElfImage
    image=ElfImage(data)
    for owner,(lo,hi,_,digest) in hooks.SPANS.items():
        source=(Path(generated)/owner).read_text()
        assert hashlib.sha256(image.read(lo,hi-lo)).hexdigest()==digest
        changed=hooks.instrument(source,owner)
        assert hooks.inverse(changed,owner)==source
        with pytest.raises(ValueError):hooks.instrument(changed,owner)
        with pytest.raises(ValueError):hooks.instrument(source.replace(f'L_{lo:08X}:\n',f'L_{lo:08X}:\n    // source drift\n',1),owner)
        with pytest.raises(ValueError):hooks.instrument(source+f'L_{lo:08X}:\n',owner)
    # Existing world sprite instrumentation composes without being reclassified
    # as HSE provenance; inverse transforms recover every original statement.
    tree=ast.parse((ROOT/'tools/instrument_resource_units.py').read_text())
    names={'sprite_block','instrument_sprite_capture','inverse_sprite_capture'}
    nodes=[node for node in tree.body if isinstance(node,ast.FunctionDef) and node.name in names or isinstance(node,ast.Assign) and any(isinstance(t,ast.Name) and t.id=='SPRITE_SPANS' for t in node.targets)]
    assert len(nodes)==4
    ns={'sha':lambda b:hashlib.sha256(b).hexdigest()}
    exec(compile(ast.Module(body=nodes,type_ignores=[]),'actual-resource-sprite-functions','exec'),ns)
    from types import SimpleNamespace
    resources=SimpleNamespace(**ns)
    source=(Path(generated)/'unit_0009.cpp').read_text()
    world=resources.instrument_sprite_capture(source,'unit_0009.cpp')
    combined=hooks.instrument(world,'unit_0009.cpp')
    assert resources.inverse_sprite_capture(hooks.inverse(combined,'unit_0009.cpp'))==source

def test_delivery_inventory():
    for filename in ('resource_profile.py','package_port.py','build_windows.py','instrument_resource_units.py'):
        source=(ROOT/'tools'/filename).read_text();ast.parse(source)
        assert 'at1_hse_owner' in source or 'hse_owner.' in source
    assert 'tools/instrument_hse_owner_units.py' in (ROOT/'tools/resource_profile.py').read_text()
