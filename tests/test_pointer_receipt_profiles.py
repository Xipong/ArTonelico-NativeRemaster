"""Actual recipe receipt inventory versus staged validator; no ELF/AOT/build needed.

Only source transformation and ELF binding are isolated. The producer's real
receipt construction, inventory hashing and output writing execute unchanged.
"""
from pathlib import Path
import sys
import pytest
ROOT=Path(__file__).resolve().parents[1]
sys.path.insert(0,str(ROOT/'tools'))
import build_windows as build
import instrument_pointer_units as pointer
import instrument_recipe_pointer_units as recipe


def produced_recipe(tmp_path,monkeypatch,desktop=True):
    project=tmp_path/'project';script=project/'tools/recipe.py'
    script.parent.mkdir(parents=True);script.write_text('fixture instrumenter identity\n')
    monkeypatch.setattr(recipe,'__file__',str(script))
    # Native fixture bytes are deliberately not code or retail data.
    names=set(pointer.DESKTOP_SOURCES)|{'native/at1_shop_pointer.hpp','native/at1_shop_pointer.cpp'}
    for name in names:
        p=project/name;p.parent.mkdir(parents=True,exist_ok=True);p.write_text(name+'\n')
    inputs={'unit_fixture.cpp':b'fixture input\n'}
    monkeypatch.setattr(recipe,'read_inputs',lambda _:dict(inputs))
    monkeypatch.setattr(recipe,'UNIT_SHA256',{'unit_fixture.cpp':'unused transform pin'})
    monkeypatch.setattr(recipe,'TARGET_UNIT_SHA256',{})
    monkeypatch.setattr(recipe,'transform_unit',lambda name,text,**kwargs:text)
    monkeypatch.setattr(recipe,'elf_binding',lambda _: {'fixture':'no ELF read'})
    result=recipe.instrument(tmp_path/'source',tmp_path/'output',tmp_path/'no-elf',desktop_modal=desktop)
    runtime=tmp_path/'runtime'
    runtime.mkdir()
    mappings=build.RECIPE_DESKTOP_NATIVE_SOURCES
    assert set(mappings)==names
    (runtime/'CMakeLists.txt').write_text('\n'.join(build._NATIVE_SOURCES.direct_cmake_source(n)
                                                   for n, staged in mappings.items() if n==staged))
    for name, staged in mappings.items():
        if name==staged:continue
        target=runtime/staged
        target.parent.mkdir(parents=True,exist_ok=True);target.write_bytes((project/name).read_bytes())
    return runtime,result


def test_recipe_actual_receipt_staged_roundtrip(tmp_path,monkeypatch):
    runtime,receipt=produced_recipe(tmp_path,monkeypatch)
    # Red on the previous implementation: set drift before staged bytes are read.
    result=build.validate_pointer_sources(runtime,receipt,mode='recipe_pointer',project=tmp_path/'project')
    assert result['native/at1_shop_pointer.cpp']==receipt['adapter_sources']['native/at1_shop_pointer.cpp']
    assert set(result)==set(build.RECIPE_DESKTOP_NATIVE_SOURCES.values())
    assert set(receipt['adapter_sources'])==set(pointer.DESKTOP_SOURCES)|{'native/at1_shop_pointer.hpp','native/at1_shop_pointer.cpp'}


@pytest.mark.parametrize('mode,desktop',[('pointer',False),('pointer',True),('menu_keyboard',True)])
def test_other_profile_inventories_unchanged(tmp_path,mode,desktop):
    expected=build.DESKTOP_NATIVE_SOURCES if desktop else build.POINTER_NATIVE_SOURCES
    assert set(build.POINTER_NATIVE_SOURCES)==set(pointer.EVD_SOURCES)
    assert set(build.DESKTOP_NATIVE_SOURCES)==set(pointer.DESKTOP_SOURCES)
    sources={}
    (tmp_path/'CMakeLists.txt').write_text('\n'.join(build._NATIVE_SOURCES.direct_cmake_source(p) for p,path in expected.items() if p==path))
    for public,staged in expected.items():
        p=tmp_path/staged;p.parent.mkdir(parents=True,exist_ok=True);p.write_text(public)
        sources[public]=build.digest(p)
    receipt={'desktop_modal':desktop,'adapter_sources':sources}
    assert build.validate_pointer_sources(tmp_path,receipt,mode=mode,project=tmp_path)=={s:sources[p] for p,s in expected.items()}
    if mode=='pointer':assert build.validate_pointer_sources(tmp_path,receipt,project=tmp_path)==build.validate_pointer_sources(tmp_path,receipt,mode=mode,project=tmp_path)
    sources['native/unexpected_adapter.hpp' if desktop else 'native/at1_shop_pointer.hpp']='not allowed'
    with pytest.raises(ValueError,match='binding set drift'):build.validate_pointer_sources(tmp_path,receipt,mode=mode,project=tmp_path)


@pytest.mark.parametrize('fault',['missing','hash','symlink','format','inert','mode'])
def test_recipe_validation_remains_closed(tmp_path,monkeypatch,fault):
    runtime,receipt=produced_recipe(tmp_path,monkeypatch)
    mode='recipe_pointer';p=tmp_path/'project/native/at1_shop_pointer.cpp'
    if fault=='missing':del receipt['adapter_sources']['native/at1_shop_pointer.cpp']
    elif fault=='hash':p.write_text('changed bytes')
    elif fault=='symlink':
        target=tmp_path/'same-bytes';target.write_bytes(p.read_bytes());p.unlink();p.symlink_to(target)
    elif fault=='format':receipt['format']='at1-pointer-unit-output-v1'
    elif fault=='inert':receipt['desktop_modal']=False
    elif fault=='mode':mode='unknown'
    with pytest.raises(ValueError):build.validate_pointer_sources(runtime,receipt,mode=mode,project=tmp_path/'project')


def test_builder_passes_explicit_mode():
    # The producer cannot select its own broader profile by injecting a field.
    source=(ROOT/'tools/build_windows.py').read_text()
    assert 'validate_pointer_sources(runtime, transformed, mode=mode)' in source
