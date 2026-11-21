"""Execute receipt builders with invented bytes; source/ELF transforms isolated."""
from pathlib import Path
import struct
import sys
import pytest
ROOT=Path(__file__).resolve().parents[1]
sys.path.insert(0,str(ROOT/'tools'))
import input_source_profiles as profiles
import instrument_pointer_units as pointer
import instrument_battle_pointer_units as battle
import instrument_menu_keyboard_units as menu
import instrument_dialogue_pointer_units as dialogue
import build_windows as build
from test_pointer_receipt_profiles import produced_recipe


def prepare(tmp_path,monkeypatch,module):
    project=tmp_path/'project';script=project/'tools'/Path(module.__file__).name
    script.parent.mkdir(parents=True);script.write_text('invented script identity\n')
    monkeypatch.setattr(module,'__file__',str(script))
    runtime=tmp_path/'runtime'
    for public in set(n for sources in profiles.SOURCE_PROFILES.values() for n in sources):
        p=project/public;p.parent.mkdir(parents=True,exist_ok=True);p.write_text(public+'\n')
        q=runtime/'runtime'/('include' if p.suffix=='.hpp' else 'src')/p.name
        q.parent.mkdir(parents=True,exist_ok=True);q.write_bytes(p.read_bytes())
    files={'unit_0007.cpp':b'invented input\n'}
    monkeypatch.setattr(module,'read_inputs',lambda _:dict(files))
    return project,runtime,files


@pytest.mark.parametrize('desktop',[False,True])
def test_actual_pointer_receipt_inventory(tmp_path,monkeypatch,desktop):
    _,runtime,files=prepare(tmp_path,monkeypatch,pointer)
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
    assert build.validate_pointer_sources(runtime,receipt)=={staged:receipt['adapter_sources'][public] for public,staged in profiles.staged_sources(profile).items()}


def test_actual_keyboard_receipt_inventory(tmp_path,monkeypatch):
    _,runtime,files=prepare(tmp_path,monkeypatch,menu)
    # The producer composes title and New Game on these two units before it
    # hashes the outputs. Exercise those transforms on invented label bodies.
    title,transition='unit_000D.cpp','unit_0073.cpp'
    def labels(pcs):
        return ''.join(f'L_{pc:08X}:\n' for pc in pcs)
    def backedge(pc):
        return f'if (c.r[15].d[0] != 0ull) {{ goto L_{pc:08X}; }}\n'
    guards=''.join(f'if (c.pc != 0x{pc:08X}u) [[unlikely]] return;\n'
                   for pc in (0x134840,0x134854,0x13485c,0x134888,0x134890))
    files[title]=(labels((0x1345b4,0x1345d8,0x1345e8,0x1346dc))+backedge(0x1346d4)
                  +labels((0x134838,0x134840))+guards+'if (c.budget < 0 && preempt(c)) { return; }\n'
                  +backedge(0x134838)+labels((0x1348a4,))).encode()
    files[transition]=labels((*menu.SITES[transition],0x2cdcf8,0x2cdd60)).encode()
    monkeypatch.setattr(menu,'UNIT_SHA256',{n:menu.sha(files[n]) for n in (title,transition)})
    data=bytearray(9974324)
    for pc,word in menu.WORDS.items():
        struct.pack_into('<I',data,pc-0xff000,word)
    elf=tmp_path/'invented-elf';elf.write_bytes(data)
    monkeypatch.setattr(menu,'ELF_SHA256',menu.sha(data))
    receipt=menu.instrument(tmp_path/'source',tmp_path/'out',elf)
    for n in (title,transition):
        assert receipt['input'][n]!=receipt['output'][n]==menu.sha((tmp_path/'out'/n).read_bytes())
    assert tuple(receipt['adapter_sources'])==profiles.DESKTOP_SOURCES
    assert set(build.validate_pointer_sources(runtime,receipt,mode='menu_keyboard'))==set(build.DESKTOP_NATIVE_SOURCES.values())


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
