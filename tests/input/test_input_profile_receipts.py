"""Check receipt builders: isolated input profiles and the composed retail keyboard path."""

import sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

import struct
import pytest
ROOT=Path(__file__).resolve().parents[2]
sys.path.insert(0,str(ROOT/'tools'))
import input_source_profiles as profiles
import instrument_pointer_units as pointer
import instrument_battle_pointer_units as battle

import instrument_dialogue_pointer_units as dialogue
import build_windows as build
from test_pointer_receipt_profiles import produced_recipe
from test_instrumentation_composition import composed


def prepare(tmp_path,monkeypatch,module):
    project=tmp_path/'project';script=project/'tools'/Path(module.__file__).name
    script.parent.mkdir(parents=True);script.write_text('invented script identity\n')
    monkeypatch.setattr(module,'__file__',str(script))
    runtime=tmp_path/'runtime';runtime.mkdir()
    mappings={public: staged for profile in profiles.SOURCE_PROFILES
              for public,staged in profiles.staged_sources(profile).items()}
    (runtime/'CMakeLists.txt').write_text('\n'.join(build._NATIVE_SOURCES.direct_cmake_source(n)
                                                   for n,staged in mappings.items() if n==staged))
    for public,staged in mappings.items():
        p=project/public;p.parent.mkdir(parents=True,exist_ok=True);p.write_text(public+'\n')
        if public==staged:continue
        q=runtime/staged
        q.parent.mkdir(parents=True,exist_ok=True);q.write_bytes(p.read_bytes())
    files={'unit_0007.cpp':b'invented input\n'}
    monkeypatch.setattr(module,'read_inputs',lambda _:dict(files))
    return project,runtime,files


@pytest.mark.parametrize('desktop',[False,True])
def test_actual_pointer_receipt_inventory(tmp_path,monkeypatch,desktop):
    project,runtime,files=prepare(tmp_path,monkeypatch,pointer)
    monkeypatch.setattr(pointer,'input_binding',lambda *_:{'hooks':{},'fixture':'ELF/source binding isolated'})
    monkeypatch.setattr(pointer,'UNIT_SHA256',{'unit_0007.cpp':'unused'})
    monkeypatch.setattr(pointer,'LABELS',{})
    monkeypatch.setattr(pointer,'MENU_LABELS',{})
    monkeypatch.setattr(pointer,'MENU_WORDS',{})
    monkeypatch.setattr(dialogue,'UNIT_SHA256',{})
    # A tiny fixture-owned field unit still goes through the whole-source hash,
    # opcode and unique-label checks; only desktop mode may publish its hook.
    field='unit_field_fixture.cpp';pc=0xff000;word=0x12345678
    files[field]=f'L_{pc:08X}:\n'.encode()
    monkeypatch.setattr(pointer,'FIELD_UNITS',{field:(pointer.sha(files[field]),{pc:word})})
    elf=tmp_path/'invented-elf';elf.write_bytes(struct.pack('<I',word))
    receipt=pointer.instrument(tmp_path/'source',tmp_path/'out',elf,desktop_modal=desktop)
    hook={f'{pc:08X}':{'unit':field,'placement':'pre_direct_field_label','word':f'{word:08X}'}}
    assert receipt['hooks']==(hook if desktop else {})
    profile='desktop' if desktop else 'evd'
    assert tuple(receipt['adapter_sources'])==profiles.SOURCE_PROFILES[profile]
    assert build.validate_pointer_sources(runtime,receipt,project=project)=={staged:receipt['adapter_sources'][public] for public,staged in profiles.staged_sources(profile).items()}


def test_actual_keyboard_receipt_inventory(composed):
    # The keyboard producer owns not only the title and transition entries,
    # but also the pinned SDK GIF STR. Check its real predecessor and outputs.
    _,receipts,stages,_=composed
    mode='menu_keyboard'
    stages_in_order=list(stages)
    prior=stages[stages_in_order[stages_in_order.index(mode)-1]]
    receipt=receipts[mode]
    for n in ('unit_000D.cpp','unit_0073.cpp','unit_008F.cpp'):
        assert receipt['input'][n]==build.digest(prior/n)
        assert receipt['input'][n]!=receipt['output'][n]==build.digest(stages[mode]/n)
    assert tuple(receipt['adapter_sources'])==profiles.DESKTOP_SOURCES
    assert set(build.validate_pointer_sources(ROOT/'upstream/runtime',receipt,mode=mode))==set(build.DESKTOP_NATIVE_SOURCES.values())


def test_actual_battle_module_receipt(tmp_path,monkeypatch):
    project,_,_=prepare(tmp_path,monkeypatch,battle)
    monkeypatch.setattr(battle,'elf_binding',lambda _:{'fixture':'no ELF read'})
    monkeypatch.setattr(battle,'UNIT_SHA256',{})
    receipt=battle.instrument(tmp_path/'source',tmp_path/'out',tmp_path/'no-elf')
    assert tuple(receipt['module'])==profiles.BATTLE_MODULE
    assert receipt['module']=={n:battle.sha((project/'native'/n).read_bytes()) for n in profiles.BATTLE_MODULE}
    assert receipt['default_inert'] is True


def test_standalone_recipe_stays_inert(tmp_path,monkeypatch):
    _,receipt=produced_recipe(tmp_path,monkeypatch,desktop=False)
    assert tuple(receipt['module'])==profiles.RECIPE_MODULE
    assert receipt['adapter_sources']=={}
    assert receipt['default_inert'] is True and receipt['original_setter_adapter_required'] is True
