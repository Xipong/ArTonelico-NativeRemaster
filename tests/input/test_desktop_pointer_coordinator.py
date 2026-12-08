"""Actual transformed AOT + existing bridges + real host queue, CPU only.
Native renderer/audio endpoints remain explicit fixture boundaries; no game launch.
"""
from __future__ import annotations
import ast
from concurrent.futures import ThreadPoolExecutor
import hashlib
import importlib.util
import os
from pathlib import Path
import re
import shutil
import struct
import subprocess
import sys
import pytest

ROOT = Path(__file__).resolve().parents[2]

sys.path.insert(0,str(ROOT/'tools'))
import instrument_pointer_units as pointer
import instrument_dialogue_pointer_units as dialogue
import instrument_menu_keyboard_units as menu_keyboard
import instrument_ui_text_units as ui_text


def load(name, path):
    spec=importlib.util.spec_from_file_location(name,path)
    module=importlib.util.module_from_spec(spec)
    sys.modules[name]=module
    spec.loader.exec_module(module)
    return module


def checked(command):
    p=subprocess.run(list(map(str,command)),capture_output=True,text=True,timeout=120)
    assert p.returncode==0,p.stdout+p.stderr
    return p.stdout


@pytest.fixture
def transformed(tmp_path, desktop_text_inputs):
    elf, generated = desktop_text_inputs
    first,last=tmp_path/'dialogue',tmp_path/'desktop'
    dialogue.instrument(generated,first,elf)
    receipt=pointer.instrument(first,last,elf,desktop_modal=True)
    return first,last,receipt


def test_exact_composition_reversible_and_drift_refused(transformed,tmp_path,desktop_text_inputs):
    ELF, _ = desktop_text_inputs
    first,last,receipt=transformed
    assert receipt['desktop_modal'] is True
    assert set(receipt['adapter_sources'])==set(pointer.DESKTOP_SOURCES)
    field = {pc: unit for unit, (_, sites) in pointer.FIELD_UNITS.items() for pc in sites}
    assert set(receipt['hooks']) == {f'{pc:08X}' for pc in {*pointer.LABELS, *pointer.MENU_LABELS, *field, 0x199650, 0x11E870}}
    for path in first.iterdir():
        if path.name in dialogue.UNIT_SHA256:
            actual=(last/path.name).read_text().replace(pointer.DESKTOP_INCLUDE + dialogue.GUEST_RAM_INCLUDE,dialogue.INCLUDE,1).replace(pointer.DESKTOP_SESSION,dialogue.NAMESPACE)
            assert actual==path.read_text()
        elif path.name in pointer.UNIT_SHA256:
            text=(last/path.name).read_text().removeprefix(pointer.DESKTOP_INCLUDE)
            for pc,(unit,_) in {**pointer.LABELS,**pointer.MENU_LABELS}.items():
                if unit==path.name:
                    text=text.replace(pointer.call(pc).replace(pointer.SESSION,pointer.DESKTOP_SESSION),'')
            text=text.replace(f'    set32(c.r[15], {pointer.DESKTOP_SESSION}.selector_pressed(c, {pointer.MUTABLE_RAM}, ld32((c.r[15].w[0] - 5584u))));\n',pointer.READ)
            assert text.encode()==path.read_bytes()
        elif path.name in pointer.FIELD_UNITS:
            text=(last/path.name).read_text().removeprefix(pointer.DESKTOP_INCLUDE)
            for pc,unit in field.items():
                if unit!=path.name: continue
                hook=f'    {pointer.DESKTOP_SESSION}.field_observe(c, 0x{pc:08X}u);\n'
                assert text.count(hook)==1
                text=text.replace(hook,'',1)
            if path.name == pointer.FIELD_CAMERA_UNIT:
                original=path.read_text().split(pointer.FIELD_CAMERA_BEGIN,1)[1].split(pointer.FIELD_CAMERA_END,1)[0]
                assert text.count(pointer.FIELD_CAMERA_CALL)==1
                text=text.removeprefix(pointer.FIELD_CAMERA_INCLUDE).replace(pointer.FIELD_CAMERA_CALL,original,1)
            assert text.encode()==path.read_bytes()
        else:
            assert (last/path.name).read_bytes()==path.read_bytes()
    # Upstream dialogue's complete bodies, not just its callback substrings, are pinned.
    drift=tmp_path/'drift';shutil.copytree(first,drift)
    with (drift/'unit_000F.cpp').open('a') as stream:stream.write('// drift\n')
    refused=tmp_path/'refused'
    with pytest.raises(ValueError,match='SHA-256 drift'):
        pointer.instrument(drift,refused,ELF,desktop_modal=True)
    assert not refused.exists()
    with pytest.raises(ValueError):
        pointer.instrument(last,tmp_path/'twice',ELF,desktop_modal=True)


def test_recipe_ui_authenticates_current_keyboard_observer(transformed):
    _, folder, _ = transformed
    owner = 'unit_000F.cpp'
    sources = {name: (folder / name).read_text() for name in (owner, 'unit_0005.cpp')}
    sources[owner] = menu_keyboard.transform_unit(owner, sources[owner])
    ui_text.validate_recipe_consumers(sources)
    call = 'menu_keyboard_observe(c, 0x0013CC38u)'
    assert sources[owner].count(call) == 1
    sources[owner] = sources[owner].replace(call, 'menu_keyboard_observe(c, 0x0013CC3Cu)')
    with pytest.raises(ValueError, match='Recipe complete AOT body drift 0013CC18'):
        ui_text.validate_recipe_consumers(sources)


def test_actual_cpu_modal_lifetimes_and_presented_mailbox(transformed,tmp_path,desktop_text_inputs):
    ELF, GENERATED = desktop_text_inputs
    cxx=os.environ.get('CXX') or shutil.which('clang++')
    if not cxx:pytest.skip('existing C++20 compiler unavailable')
    _,original_out,_=transformed
    out=tmp_path/'equipment'
    menu_keyboard.instrument(original_out,out,ELF)
    for name in menu_keyboard.UNIT_SHA256:
        with pytest.raises(ValueError): menu_keyboard.transform_unit(name,(original_out/name).read_text()+'\n')
        with pytest.raises(ValueError): menu_keyboard.transform_unit(name,(out/name).read_text())
    runtime=ROOT/'upstream/runtime'
    inc=['-I'+str(ROOT/'native'),'-I'+str(runtime/'runtime/include'),'-I'+str(runtime/'host'),
         '-I'+str(runtime/'engine/include')]
    checked_units = [out/n for n in dict.fromkeys([*pointer.UNIT_SHA256,*dialogue.UNIT_SHA256,*menu_keyboard.UNIT_SHA256])]
    with ThreadPoolExecutor(max_workers=2) as pool:
        list(pool.map(lambda unit: checked([cxx,'-std=c++20','-fsyntax-only',*inc,'-I'+str(out),unit]),
                      checked_units))
    old=load('desktop_dialogue_fixture',ROOT/'tests/input/test_native_dialogue_pointer.py')
    craft=load('desktop_menu_fixture',ROOT/'tests/input/test_native_crafting_pointer.py')
    evd=load('desktop_evd_fixture',ROOT/'tests/input/test_native_pointer.py')
    # Reuse the established fixture endpoint stubs verbatim; never ship private AOT.
    tree=ast.parse((ROOT/'tests/input/test_native_dialogue_pointer.py').read_text())
    method=next(n for n in ast.walk(tree) if isinstance(n,ast.FunctionDef) and n.name=='test_actual_transformed_native_and_host_contract')
    source=next(n.value.value for n in method.body if isinstance(n,ast.Assign) and any(isinstance(t,ast.Name) and t.id=='source' for t in n.targets))
    source=source.replace('#include "at1_dialogue_pointer.hpp"',
        '#include "at1_desktop_pointer.hpp"\n#include "at1_backdrop_source.hpp"')
    # The prerequisite text transform is present in the pinned AOT. Text
    # replacement is an explicit fixture boundary, not the subject of this
    # coordinator test; allow only its one exercised draw-site observer.
    source=source.replace('using namespace ps2;', 'using namespace ps2;\nnamespace ps2::at1_text { bool observe(Cpu&,std::uint32_t pc){if(pc!=0x1401e0)throw std::runtime_error("unexpected text observer");return false;} }', 1)
    source+='''
namespace ps2 { void slow_ld128(std::uint32_t,Reg128&){throw std::runtime_error("unexpected vector MMIO");} }
'''
    # Shared selector must execute the real transformed function, not the old
    # dialogue fixture's renderer stub (entry 135 vs renderer entries 185/188).
    source=source.replace('void unit_0007(Cpu &c,std::uint32_t e,std::uint32_t d){',
        'void native_confirm(Cpu&,std::uint32_t,std::uint32_t);\nvoid unit_0007(Cpu &c,std::uint32_t e,std::uint32_t d){if(e==135){native_confirm(c,0,d);return;}')
    source=source.replace('if(c.r[4].w[0]!=21)', 'if(c.r[4].w[0]!=21 && c.r[4].w[0]!=16)')
    source+='namespace ps2::kernel { bool scroll_recipe_pointer_focus(Cpu&,std::uint32_t,std::uint32_t,int,int){throw std::runtime_error("unexpected recipe scroll in legacy fixture");} }\n'
    source+='namespace ps2::kernel { bool set_recipe_pointer_focus(Cpu&,std::uint32_t,std::uint32_t,int,int){throw std::runtime_error("unexpected recipe setter in legacy fixture");} }\n'
    source+='namespace ps2::kernel { bool set_items_pointer_focus(Cpu&,std::uint32_t,std::uint32_t,int,int){throw std::runtime_error("unexpected Items setter in legacy fixture");} }\n'
    source+='namespace ps2::kernel { bool set_shop_pointer_focus(Cpu&,std::uint32_t,std::uint32_t,std::uint32_t,int,int,bool){return false;} bool select_items_target(Cpu&,std::uint32_t,std::uint32_t,int){return false;} bool select_shop_confirmation(Cpu&,std::uint32_t,std::uint32_t,int){return false;}\nbool select_items_confirmation(Cpu&,std::uint32_t,int){throw std::runtime_error("unexpected Items confirmation setter");}\nbool select_items_category(Cpu&,std::uint32_t,int){throw std::runtime_error("unexpected category setter in legacy fixture");} }\n'
    source+='namespace ps2::kernel { bool scroll_items_pointer_focus(Cpu&,std::uint32_t,std::uint32_t,int,int){throw std::runtime_error("unexpected Items setter in legacy fixture");} }\n'
    source+='namespace ps2::kernel { bool set_battle_pointer_focus(Cpu&,std::uint32_t,std::uint32_t,int){throw std::runtime_error("unexpected battle setter in legacy fixture");} }\n'
    source+='int native_dispatch_id=-1;\nvoid unit_006F(Cpu&c,std::uint32_t e,std::uint32_t){if(e!=399)throw std::runtime_error("unselected main dispatcher");native_dispatch_id=c.r[4].w[0];c.pc=c.r[31].w[0];}\n'
    part,wrap=old.part,old.wrap
    for unselected in ('native_init','native_rank','native_countdown'):
        source+=f'void {unselected}(Cpu&,std::uint32_t,std::uint32_t){{throw std::runtime_error("unselected {unselected}");}}\n'
    f=(out/'unit_000F.cpp').read_text();g=(out/'unit_0010.cpp').read_text()
    orig=(GENERATED/'unit_000F.cpp').read_text();text=(GENERATED/'unit_000C.cpp').read_text()
    for name,body in [
        ('native_birth',part(f,0x13eff8,0x13effc)),
        ('native_hide_name',part(orig,0x13f6e4,0x13f704)),
        ('native_tails_off',part(orig,0x13f7bc,0x13f810)),
        ('native_no_name',part(orig,0x13ff58,0x13ffc4).replace('[[clang::musttail]] return unit_0010(c, 10u, depth);','goto L_00140028;')+part(g,0x140028,0x140048)),
        ('native_draw',part(g,0x140188,0x1401f4)),
        ('native_consumer',part(f,0x13eb98,0x13ec40)),
        ('native_ready',part(f,0x13e480,0x13e4c0)),
        ('native_fastforward',part(text,0x132510,0x132584)),
        ('native_length',part(text,0x1326a0,0x1327f4)),
        ('native_corners',part((GENERATED/'unit_0008.cpp').read_text(),0x120e4c,0x120ef4)),
    ]:source+=wrap(name,body)
    tails=part(orig,0x13f7bc,0x13f9e4)
    line=next(x for x in tails.splitlines() if 'const std::uint32_t t = c.r[15].w[0]' in x)
    data=ELF.read_bytes()
    targets=sorted(set(struct.unpack_from('<8I',data,0x98a2b0-0xff000)))
    source+=wrap('native_tails',tails.replace(line,'switch(c.r[15].w[0]){'+''.join(f'case 0x{a:08X}:goto L_{a:08X};' for a in targets)+'default:throw std::runtime_error("tail dispatch");}'))
    ordinary=part(orig,0x13fea0,0x13ffc4).replace('[[clang::musttail]] return unit_0010(c, 10u, depth);','goto L_00140028;')
    source+=wrap('native_ordinary',ordinary+part(g,0x140004,0x140064)+part(g,0x140184,0x1401f4))
    selector=part((out/'unit_0007.cpp').read_text(),0x11e830,0x11efbc)
    # Production recipe-pointer pass adds this distinct cancel-read operand.
    # The legacy fixture pipeline stops before that pass, so reproduce its exact seam.
    cancel_read='    set32(c.r[15], ld32((c.r[15].w[0] - 5584u)));\n    c.r[15].d[0] = c.r[15].d[0] & 16384ull;'
    assert selector.count(cancel_read)==1
    selector=selector.replace(cancel_read,cancel_read.replace('ld32((c.r[15].w[0] - 5584u))','ps2::at1_desktop_pointer::session().selector_cancel_pressed(c, std::span<std::uint8_t>(ps2::PS2_RAM, ps2::kRamSize), ld32((c.r[15].w[0] - 5584u)))'))
    source+=wrap('native_confirm',selector)
    source+=wrap('native_main_result',part((out/'unit_006F.cpp').read_text(),0x2bf5b0,0x2bf5dc))
    # Actual result=2 branch and native cleanup/unwind; cleanup callees are explicit boundaries.
    menu=(out/'unit_006F.cpp').read_text()
    source+='void unit_0002(Cpu&,std::uint32_t,std::uint32_t);void unit_000A(Cpu&,std::uint32_t,std::uint32_t);\n'
    source+=wrap('native_main_cancel',part(menu,0x2bf608,0x2bf610)+part(menu,0x2bf6ac,0x2bf6f8))
    source+='int main_cleanup_count=0;\nvoid unit_0002(Cpu&c,std::uint32_t e,std::uint32_t){if(e!=49)throw std::runtime_error("main cleanup");++main_cleanup_count;c.pc=c.r[31].w[0];}\nvoid unit_000A(Cpu&c,std::uint32_t e,std::uint32_t){if(e!=189&&e!=240)throw std::runtime_error("main cleanup resource");++main_cleanup_count;c.pc=c.r[31].w[0];}\n'
    # Direct-label hook + first native statement, and real common draw epilogue.
    for pc,(unit,_) in {**pointer.LABELS,**pointer.MENU_LABELS}.items():
        unittext=(out/unit).read_text();at=unittext.index(f'L_{pc:08X}:\n')
        fragment=''.join(unittext[at:].splitlines(True)[:3])
        fragment=re.sub(r'^    if \(ps2::at1_text::observe[^\n]+\n','',fragment,flags=re.M)
        source+=f'void hook_{pc:08X}(Cpu&c){{{fragment}}}\n'
    source+='void common_draw(Cpu&c){'+part((out/'unit_006F.cpp').read_text(),0x2bee10,0x2bee40)+'}\n'
    for name,pcs in menu_keyboard.SITES.items():
        unittext=(out/name).read_text()
        for pc in pcs:
            at=unittext.index(f'L_{pc:08X}:\n')
            source+=f'void equipment_hook_{pc:08X}(Cpu&c){{'+''.join(unittext[at:].splitlines(True)[:3])+'}\n'
    source+=wrap('equipment_selector_native',part((out/'unit_0070.cpp').read_text(),0x2c2178,0x2c21ac))
    tabs=part((out/'unit_0070.cpp').read_text(),0x2c3ef4,0x2c3fe8)
    # Stitch original cross-unit tail labels, without replacing its input logic.
    whole=(out/'unit_0070.cpp').read_text()
    tabs+=whole[whole.index('L_002C3FE8:'):whole.index('\n}\n',whole.index('L_002C3FE8:'))]
    for entry,pc in [(1,0x2c4000),(3,0x2c400c),(4,0x2c4010)]:
        tabs=tabs.replace(f'[[clang::musttail]] return unit_0071(c, {entry}u, depth);',f'goto L_{pc:08X};')
    tail=(GENERATED/'unit_0071.cpp').read_bytes()
    assert hashlib.sha256(tail).hexdigest()=='e44718855b43b5f703abe928de40c7d11d95526c46ced1ff2f830dcaa1a5e3c5'
    tabs+='\n'+part(tail.decode(),0x2c4000,0x2c401c)
    source+=wrap('status_tabs_native',tabs)
    slot_source=(GENERATED/'unit_0082.cpp').read_bytes()
    assert hashlib.sha256(slot_source).hexdigest()=='0204c88621c6a6d7f6f464e7a82b821192a8304673200cc226dcaeab99af8b13'
    source=source.replace('void unit_000C(Cpu &c,std::uint32_t e,std::uint32_t d){',
        'void unit_000C(Cpu &c,std::uint32_t e,std::uint32_t d){if(e==327){if(c.r[4].w[0]!=5)throw std::runtime_error("unexpected slot preview");c.pc=c.r[31].w[0];return;}')
    source=source.replace('c.r[4].w[0]!=16)', 'c.r[4].w[0]!=16 && c.r[4].w[0]!=17 && c.r[4].w[0]!=18 && c.r[4].w[0]!=20)')
    source+='void save_timer(Cpu&,std::uint32_t,std::uint32_t);void save_busy(Cpu&,std::uint32_t,std::uint32_t);void save_set(Cpu&,std::uint32_t,std::uint32_t);void save_get(Cpu&,std::uint32_t,std::uint32_t);\n'
    source+='void unit_0083(Cpu&c,std::uint32_t e,std::uint32_t d){if(e==151)save_timer(c,0,d);else if(e==153)save_busy(c,0,d);else if(e==187)save_set(c,0,d);else if(e==188)save_get(c,0,d);else throw std::runtime_error("unselected Save native edge");}\n'
    unit=(out/'unit_0083.cpp').read_text()
    for name,lo,hi in [('save_timer',0x30cac0,0x30cadc),('save_busy',0x30cadc,0x30caf8),('save_set',0x30cf34,0x30cf4c),('save_get',0x30cf4c,0x30cf60)]:source+=wrap(name,part(unit,lo,hi))
    source+=wrap('save_slots_native',part(slot_source.decode(),0x30bd4c,0x30bfb0))
    source=source.replace('void unit_0010(Cpu &c,std::uint32_t e,std::uint32_t){',
        'void shop_generic(Cpu&,std::uint32_t,std::uint32_t);void shop_hide(Cpu&,std::uint32_t,std::uint32_t);\nvoid unit_0010(Cpu &c,std::uint32_t e,std::uint32_t d){if(e==221){shop_generic(c,0,d);return;}if(e==289){shop_hide(c,0,d);return;}')
    source+='void shop_list(Cpu&,std::uint32_t,std::uint32_t);\nvoid unit_0079(Cpu&c,std::uint32_t e,std::uint32_t d){if(e!=249)throw std::runtime_error("unselected Shop list");shop_list(c,0,d);}\n'
    source+='void install_slot_hide(Cpu&,std::uint32_t,std::uint32_t);\nvoid unit_0087(Cpu&c,std::uint32_t e,std::uint32_t d){if(e==136){install_slot_hide(c,0,d);return;}throw std::runtime_error("unselected Shop preview refresh");}\n'
    shop_unit=(GENERATED/'unit_0079.cpp').read_bytes()
    assert hashlib.sha256(shop_unit).hexdigest()=='e53e46665e2bb88e108adc6843139661d6957027c71cee98f68e763286fd5605'
    source+=wrap('shop_list',part(shop_unit.decode(),0x2e62b0,0x2e62d4))
    source+=wrap('shop_generic',part((GENERATED/'unit_0010.cpp').read_text(),0x142294,0x142338))
    source+=wrap('shop_hide',part((GENERATED/'unit_0010.cpp').read_text(),0x14302c,0x14305c))
    source+=wrap('shop_buy_native',part((out/'unit_0077.cpp').read_text(),0x2dc1f0,0x2dc290))
    source+=wrap('shop_sell_native',part((out/'unit_0077.cpp').read_text(),0x2dcc9c,0x2dcd3c))
    source=source.replace('void unit_006F(Cpu&c,std::uint32_t e,std::uint32_t){',
        'void shop_root_widget(Cpu&,std::uint32_t,std::uint32_t);\nvoid unit_006F(Cpu&c,std::uint32_t e,std::uint32_t d){if(e==274){shop_root_widget(c,0,d);return;}')
    source+=wrap('shop_root_widget',part((out/'unit_006F.cpp').read_text(),0x2bec40,0x2bec78))
    root_body=part((out/'unit_0076.cpp').read_text(),0x2dbfd0,0x2dc000) if 'L_002DC000:' in (out/'unit_0076.cpp').read_text() else (out/'unit_0076.cpp').read_text().split('L_002DBFD0:',1)[1].split('\n}\n',1)[0]
    if not root_body.startswith('L_002DBFD0:'):root_body='L_002DBFD0:'+root_body
    for entry,pc in [(1,0x2dc000),(2,0x2dc008),(3,0x2dc048)]:root_body=root_body.replace(f'[[clang::musttail]] return unit_0077(c, {entry}u, depth);',f'goto L_{pc:08X};')
    root_body+='\n'+part((out/'unit_0077.cpp').read_text(),0x2dc000,0x2dc058)
    source+=wrap('shop_root_native',root_body)
    source=source.replace('void unit_0007(Cpu &c,std::uint32_t e,std::uint32_t d){',
        'void qty_numeric(Cpu&,std::uint32_t,std::uint32_t);void qty_inc(Cpu&,std::uint32_t,std::uint32_t);void qty_dec(Cpu&,std::uint32_t,std::uint32_t);\nvoid unit_0007(Cpu &c,std::uint32_t e,std::uint32_t d){if(e==176){qty_numeric(c,0,d);return;}if(e==183){qty_inc(c,0,d);return;}if(e==184){qty_dec(c,0,d);return;}')
    source+='namespace ps2 {void breakpoint(Cpu&,std::uint32_t){throw std::runtime_error("unexpected quantity divide by zero");}}\n'
    source+='void qty_widget(Cpu&,std::uint32_t,std::uint32_t);void qty_hide(Cpu&,std::uint32_t,std::uint32_t);\nvoid unit_0082(Cpu&c,std::uint32_t e,std::uint32_t d){if(e==209)qty_widget(c,0,d);else if(e==220)qty_hide(c,0,d);else throw std::runtime_error("unselected quantity edge");}\n'
    for name,lo,hi in [('qty_numeric',0x11f7e4,0x11fa80),('qty_inc',0x11fa80,0x11fb28),('qty_dec',0x11fb28,0x11fbf0)]:source+=wrap(name,part((out/'unit_0007.cpp').read_text(),lo,hi))
    for name,lo,hi in [('qty_widget',0x3093d4,0x30944c),('qty_hide',0x3095e4,0x30961c)]:source+=wrap(name,part(slot_source.decode(),lo,hi))
    source+=wrap('shop_buy_quantity',part((out/'unit_0077.cpp').read_text(),0x2dc5e8,0x2dc650))
    source+=wrap('shop_sell_quantity',part((out/'unit_0077.cpp').read_text(),0x2dcf9c,0x2dd004))
    source=source.replace('c.r[4].w[0]!=20)', 'c.r[4].w[0]!=20 && c.r[4].w[0]!=24)')
    source+=wrap('shop_buy_confirmation',part((out/'unit_0077.cpp').read_text(),0x2dc770,0x2dc810))
    source+=wrap('shop_sell_confirmation',part((out/'unit_0077.cpp').read_text(),0x2dd124,0x2dd1c4))
    source=source.replace('void unit_0007(Cpu &c,std::uint32_t e,std::uint32_t d){',
        'void indexed_step(Cpu&,std::uint32_t,std::uint32_t);void indexed_move(Cpu&,std::uint32_t,std::uint32_t);void indexed_scroll(Cpu&,std::uint32_t,std::uint32_t);\nvoid unit_0007(Cpu &c,std::uint32_t e,std::uint32_t d){if(e==148){indexed_step(c,0,d);return;}if(e==153){indexed_move(c,0,d);return;}if(e==157){indexed_scroll(c,0,d);return;}')
    for name,lo,hi in [('indexed_step',0x11efbc,0x11f238),('indexed_move',0x11f238,0x11f31c),('indexed_scroll',0x11f31c,0x11f3d0)]:source+=wrap(name,part((out/'unit_0007.cpp').read_text(),lo,hi))
    source+=wrap('indexed_root_native',part((out/'unit_0071.cpp').read_text(),0x2c666c,0x2c66e4))
    source+='void cards_list(Cpu&,std::uint32_t,std::uint32_t);void cards_hide(Cpu&,std::uint32_t,std::uint32_t);\nvoid unit_0071(Cpu&c,std::uint32_t e,std::uint32_t d){if(e==405)cards_list(c,0,d);else if(e==431)cards_hide(c,0,d);else throw std::runtime_error("unselected Cards preview edge");}\n'
    source+=wrap('cards_list',part((out/'unit_0071.cpp').read_text(),0x2c6da8,0x2c6dc4))
    source+=wrap('cards_hide',part((out/'unit_0071.cpp').read_text(),0x2c7358,0x2c7374))
    source=source.replace('void unit_0010(Cpu &c,std::uint32_t e,std::uint32_t d){', 'void cards_list_hide(Cpu&,std::uint32_t,std::uint32_t);\nvoid unit_0010(Cpu &c,std::uint32_t e,std::uint32_t d){if(e==260){cards_list_hide(c,0,d);return;}')
    source+=wrap('cards_list_hide',part((GENERATED/'unit_0010.cpp').read_text(),0x142a58,0x142a7c))
    source=source.replace('void unit_0007(Cpu &c,std::uint32_t e,std::uint32_t d){', 'void cards_fade(Cpu&,std::uint32_t,std::uint32_t);\nvoid unit_0007(Cpu &c,std::uint32_t e,std::uint32_t d){if(e==117){cards_fade(c,0,d);return;}')
    source+=wrap('cards_fade',part((out/'unit_0007.cpp').read_text(),0x11e530,0x11e560))
    source+='void unit_0072(Cpu&,std::uint32_t,std::uint32_t);void unit_007C(Cpu&,std::uint32_t,std::uint32_t);\n'
    source+='void unit_0021(Cpu&,std::uint32_t,std::uint32_t);void unit_0022(Cpu&,std::uint32_t,std::uint32_t);\n'
    for unit_id in ['0076']:source+=f'void unit_{unit_id}(Cpu&,std::uint32_t,std::uint32_t){{throw std::runtime_error("unselected Cards game-data edge");}}\n'
    for i,lo,hi in [(1,0x2c67a0,0x2c68c4),(2,0x2c6974,0x2c69fc),(3,0x2c6aac,0x2c6b34),(4,0x2c6be4,0x2c6c6c)]:source+=wrap('cards_child_'+str(i),part((out/'unit_0071.cpp').read_text(),lo,hi))
    card_source=(GENERATED/'unit_0072.cpp').read_bytes();assert hashlib.sha256(card_source).hexdigest()=='02876c302ea9d7eab3e5a9da0d24a49fbd7cf81db0bc4ab44940ca6b6dba3518'
    source+='void cards_detail_hide(Cpu&,std::uint32_t,std::uint32_t);\nvoid unit_0072(Cpu&c,std::uint32_t e,std::uint32_t d){if(e==15)cards_detail_hide(c,0,d);else throw std::runtime_error("unselected Cards detail edge");}\n'
    source+=wrap('cards_detail_hide',part(card_source.decode(),0x2c8118,0x2c8134))
    card_source=(GENERATED/'unit_007C.cpp').read_bytes();assert hashlib.sha256(card_source).hexdigest()=='8ec5f17e3981cf9894a3ce0f6daa6df0a73c4214fbb978ae644c5e9cc9ea424b'
    source+='void cards_item_hide(Cpu&,std::uint32_t,std::uint32_t);\nvoid unit_007C(Cpu&c,std::uint32_t e,std::uint32_t d){if(e==156)cards_item_hide(c,0,d);else throw std::runtime_error("unselected Cards detail edge");}\n'
    source+=wrap('cards_item_hide',part(card_source.decode(),0x2f10e8,0x2f1104))
    for name,lo,hi in [('formation_root_selector',0x2c939c,0x2c93bc),('formation_party_selector',0x2c9d8c,0x2c9da8),('formation_support_selector',0x2ca540,0x2ca57c)]:
        source+=wrap(name,part((out/'unit_0072.cpp').read_text(),lo,hi))
    source+=wrap('formation_list_selector',part((GENERATED/'unit_0086.cpp').read_text(),0x31bfc4,0x31bfe0))
    source+=wrap('song_tabs_selector',part((out/'unit_0072.cpp').read_text(),0x2caf10,0x2caf2c))
    source+=wrap('help_root_native',part((out/'unit_0073.cpp').read_text(),0x2ccecc,0x2ccf7c))
    source+=wrap('help_child_native',part((out/'unit_0073.cpp').read_text(),0x2cd160,0x2cd268))
    source=source.replace('void unit_0007(Cpu &c,std::uint32_t e,std::uint32_t d){',
        'void popup_size(Cpu&,std::uint32_t,std::uint32_t);void popup_cells(Cpu&,std::uint32_t,std::uint32_t);void popup_clear(Cpu&,std::uint32_t,std::uint32_t);\nvoid unit_0007(Cpu &c,std::uint32_t e,std::uint32_t d){if(e==160){popup_size(c,0,d);return;}if(e==162){popup_cells(c,0,d);return;}if(e==158){popup_clear(c,0,d);return;}')
    for name,lo,hi in [('popup_initialize',0x11e6d4,0x11e7ac),('popup_size',0x11f3fc,0x11f420),('popup_cells',0x11f420,0x11f540),('popup_clear',0x11f3d0,0x11f3fc)]:source+=wrap(name,part((out/'unit_0007.cpp').read_text(),lo,hi))
    source+=wrap('popup_activate',part((out/'unit_006F.cpp').read_text(),0x2beb6c,0x2bebb8))
    title=(GENERATED/'unit_0074.cpp').read_bytes()
    assert hashlib.sha256(title).hexdigest()=='6cf57055e9119af872152248504048c804aceef1751639967303c62beab678ab'
    source=source.replace('void unit_0007(Cpu &c,std::uint32_t e,std::uint32_t d){', 'void title_fade(Cpu&,std::uint32_t,std::uint32_t);\nvoid unit_0007(Cpu &c,std::uint32_t e,std::uint32_t d){if(e==116){title_fade(c,0,d);return;}')
    source+=wrap('title_fade',part((out/'unit_0007.cpp').read_text(),0x11e504,0x11e530))
    source+=wrap('title_stage_initialize',part(title.decode(),0x2d3a00,0x2d3a48))
    source+=wrap('title_choices_initialize',part(title.decode(),0x2d3a48,0x2d3bec))
    source+=wrap('title_selector_call',part(title.decode(),0x2d3c04,0x2d3c0c))
    extra=(GENERATED/'unit_0075.cpp').read_bytes()
    assert hashlib.sha256(extra).hexdigest()=='864668269284fe1ff103b2bfacbf6dcb7b8511442f4fd1400062add87e5547a6'
    source=source.replace('void unit_006F(Cpu&c,std::uint32_t e,std::uint32_t d){',
        'void extra_popup_init(Cpu&,std::uint32_t,std::uint32_t);void extra_popup_bind(Cpu&,std::uint32_t,std::uint32_t);void extra_popup_position(Cpu&,std::uint32_t,std::uint32_t);void popup_activate(Cpu&,std::uint32_t,std::uint32_t);\nvoid unit_006F(Cpu&c,std::uint32_t e,std::uint32_t d){if(e==265){extra_popup_init(c,0,d);return;}if(e==268){popup_activate(c,0,d);return;}if(e==270){extra_popup_bind(c,0,d);return;}if(e==273){extra_popup_position(c,0,d);return;}')
    source=source.replace('void unit_0007(Cpu &c,std::uint32_t e,std::uint32_t d){','void popup_initialize(Cpu&,std::uint32_t,std::uint32_t);\nvoid unit_0007(Cpu &c,std::uint32_t e,std::uint32_t d){if(e==127){popup_initialize(c,0,d);return;}')
    source=source.replace('void unit_000F(Cpu &c,std::uint32_t e,std::uint32_t d){','void extra_fade_init(Cpu&,std::uint32_t,std::uint32_t);\nvoid unit_000F(Cpu &c,std::uint32_t e,std::uint32_t d){if(e==157){extra_fade_init(c,0,d);return;}')
    source+=wrap('extra_fade_init',part(orig,0x13d268,0x13d27c))
    for name,lo,hi in [('extra_popup_init',0x2beb0c,0x2beb6c),('extra_popup_bind',0x2bebb8,0x2bec34),('extra_popup_position',0x2bec34,0x2bec40)]:source+=wrap(name,part((GENERATED/'unit_006F.cpp').read_text(),lo,hi))
    source+=wrap('extra_initialize',part(extra.decode(),0x2d41c8,0x2d429c))
    # Stop at the first list-construction call: mapping is the original code,
    # the renderer/list allocation boundary is explicit and never executed.
    source=source.replace('void unit_0010(Cpu &c,std::uint32_t e,std::uint32_t d){', 'void unit_0010(Cpu &c,std::uint32_t e,std::uint32_t d){if(e==270){if(c.r[5].w[0]!=7||c.r[7].w[0]!=1)throw std::runtime_error("music list shape");c.pc=0x765431;return;}')
    source+='int music_command=-1;\nvoid unit_0012(Cpu&c,std::uint32_t e,std::uint32_t){if(e!=106)throw std::runtime_error("unexpected music endpoint");music_command=c.r[4].sw[0];c.pc=c.r[31].w[0];}\n'
    source+=wrap('music_hall_map',part(extra.decode(),0x2d6a04,0x2d6aa8))
    source+=wrap('music_hall_update',part(extra.decode(),0x2d6b54,0x2d6bdc))
    source+=wrap('movie_theater_map',part(extra.decode(),0x2d6dc4,0x2d6e70))
    source+='void unit_0013(Cpu&,std::uint32_t,std::uint32_t);\n'
    source+=wrap('movie_theater_update',part(extra.decode(),0x2d6f10,0x2d7034))
    source+=wrap('movie_owned_update',part((out/'unit_0075.cpp').read_text(),0x2d6f10,0x2d7034))
    # Gallery resource commands and low-level renderer endpoints are capture-only.
    # The complete Gallery callback, resource wrapper and image renderer execute.
    source=source.replace('void unit_000C(Cpu &c,std::uint32_t e,std::uint32_t d){', 'std::vector<int> gallery_resources;bool gallery_capture=false,gallery_skip_image=false;unsigned gallery_image_packets=0;\nvoid unit_000C(Cpu &c,std::uint32_t e,std::uint32_t d){if(gallery_capture&&e==327){gallery_resources.push_back(c.r[4].sw[0]);c.pc=c.r[31].w[0];return;}')
    source=source.replace('void unit_0004(Cpu &c,std::uint32_t e,std::uint32_t){', 'void unit_0004(Cpu &c,std::uint32_t e,std::uint32_t){if(gallery_capture&&(e==264||e==119)){if(e==119)++gallery_image_packets;c.pc=c.r[31].w[0];return;}')
    source=source.replace('void unit_0007(Cpu &c,std::uint32_t e,std::uint32_t d){', 'void unit_0007(Cpu &c,std::uint32_t e,std::uint32_t d){if(gallery_capture&&e==106&&c.r[31].w[0]==0x2d73b4){c.pc=c.r[31].w[0];return;}')
    source=source.replace('void unit_0071(Cpu&c,std::uint32_t e,std::uint32_t d){', 'void unit_0071(Cpu&c,std::uint32_t e,std::uint32_t d){if(gallery_capture&&e==213&&c.r[31].w[0]==0x2d73c0){c.pc=c.r[31].w[0];return;}')
    source=source.replace('void unit_0010(Cpu &c,std::uint32_t e,std::uint32_t d){', 'void unit_0010(Cpu &c,std::uint32_t e,std::uint32_t d){if(gallery_capture&&e==239&&c.r[31].w[0]==0x2d73cc){c.pc=c.r[31].w[0];return;}')
    # Resource loading and GPU upload are controlled endpoints. Execute the
    # real native band author with a decoded source allocation and material.
    source+='''
void gallery_native_image() {
    namespace backdrop=::at1::backdrop;
    constexpr unsigned storage=0x1900000;
    st32(0x58e058,storage);
    std::memset(PS2_RAM+storage+backdrop::current_offset,0x27,backdrop::rgb_bytes);
    std::memset(PS2_RAM+storage+backdrop::old_offset,0x63,backdrop::rgb_bytes);
    st64(backdrop::descriptor+32,(1ull<<20)|(10ull<<26)|(5ull<<30));
    at1_tim2_transfer::submit.store(+[](Cpu&,unsigned display,const at1_tim2_transfer::Upload &image) {
        if(!gallery_capture || display!=backdrop::display || !image.valid() ||
           image.source!=at1_tim2_transfer::SourceIdentity{backdrop::descriptor,0,0} ||
           image.width!=1024 || image.height!=backdrop::band_height || image.format!=1)
            throw std::runtime_error("unexpected Gallery native image publication");
        return true;
    });
}
'''
    source+='void gallery_image(Cpu&,std::uint32_t,std::uint32_t);void gallery_image_wrapper(Cpu&,std::uint32_t,std::uint32_t);\nvoid unit_000D(Cpu&c,std::uint32_t e,std::uint32_t d){if(!gallery_capture)throw std::runtime_error("unexpected Gallery renderer");if(e==91){gallery_image_wrapper(c,0,d);return;}if(e==47){if(gallery_skip_image){c.pc=c.r[31].w[0];return;}gallery_native_image();gallery_image(c,0,d);return;}if(e==43){++gallery_image_packets;c.pc=c.r[31].w[0];return;}throw std::runtime_error("unselected Gallery image path");}\n'
    source+='void unit_0001(Cpu&c,std::uint32_t e,std::uint32_t){if(!gallery_capture||e!=259)throw std::runtime_error("unselected Gallery context flush");c.pc=c.r[31].w[0];}\nvoid unit_008F(Cpu&c,std::uint32_t e,std::uint32_t){if(!gallery_capture||e!=132)throw std::runtime_error("unselected Gallery slow image path");c.pc=c.r[31].w[0];}\nvoid unit_0090(Cpu&c,std::uint32_t e,std::uint32_t){if(!gallery_capture||e!=314)throw std::runtime_error("unselected Gallery slow image state");c.pc=c.r[31].w[0];}\n'
    source+=wrap('gallery_map_native',part(extra.decode(),0x2d7128,0x2d7250))
    source+=wrap('gallery_update_native',part(extra.decode(),0x2d7424,0x2d75f4))
    source+=wrap('gallery_draw_native',part((out/'unit_0075.cpp').read_text(),0x2d7340,0x2d73e0))
    source+=wrap('gallery_image_wrapper',part((out/'unit_000D.cpp').read_text(),0x134c34,0x134cd0))
    source+=wrap('gallery_image',part((out/'unit_000D.cpp').read_text(),0x1345e8,0x1348d0))
    # Capture-only media endpoints: no decode, audio, files, waits or unlock writes.
    source=source.replace('int music_command=-1;', 'std::vector<std::pair<unsigned,int>> movie_calls;\nint music_command=-1;')
    source=source.replace('if(e!=106)throw std::runtime_error("unexpected music endpoint");music_command=c.r[4].sw[0];', 'if(e==123){movie_calls.emplace_back(0x148e20,0);c.pc=c.r[31].w[0];return;}if(e==152){movie_calls.emplace_back(0x1491fc,c.r[4].sw[0]);c.pc=c.r[31].w[0];return;}if(e!=106)throw std::runtime_error("unexpected music endpoint");movie_calls.emplace_back(0x148b84,c.r[4].sw[0]);music_command=c.r[4].sw[0];')
    source=source.replace('void unit_0011(Cpu &c,std::uint32_t e,std::uint32_t){', 'extern std::vector<std::pair<unsigned,int>> movie_calls;bool movie_capture=false;\nvoid unit_0011(Cpu &c,std::uint32_t e,std::uint32_t){if(movie_capture&&((e==309&&c.r[31].w[0]==0x2d6f88)||(e==318&&(c.r[31].w[0]==0x2d6fd0||c.r[31].w[0]==0x2d7008)))){movie_calls.emplace_back(e==309?0x146a30:0x146bec,c.r[4].sw[0]);c.pc=c.r[31].w[0];return;}')
    source+='void(*movie_playback_probe)()=nullptr;\nvoid unit_0013(Cpu&c,std::uint32_t e,std::uint32_t){if(e!=58&&e!=61)throw std::runtime_error("unexpected movie endpoint");if(movie_playback_probe)movie_playback_probe();movie_calls.emplace_back(e==58?0x14c8bc:0x14c8e8,c.r[4].sw[0]);c.pc=c.r[31].w[0];}\n'

    source=source.replace('void unit_0007(Cpu &c,std::uint32_t e,std::uint32_t d){','void unit_0007(Cpu &c,std::uint32_t e,std::uint32_t d){if(e==77){c.pc=0x765430;return;}')
    source+=wrap('music_selector_activate',part((GENERATED/'unit_0010.cpp').read_text(),0x1427a8,0x14281c))
    source=source.replace('void unit_0010(Cpu &c,std::uint32_t e,std::uint32_t d){','void unit_0010(Cpu &c,std::uint32_t e,std::uint32_t d){if(e==203){c.pc=0x765429;return;}')
    source+=wrap('music_list_initialize',part((GENERATED/'unit_0010.cpp').read_text(),0x142158,0x1421c0))
    # Run original table-selecting constructor and record assignments. Initialization
    # has already executed above; only presentation layout is a stopping boundary.
    source=source.replace('void unit_0010(Cpu &c,std::uint32_t e,std::uint32_t d){', 'void music_constructor_body(Cpu&,std::uint32_t,std::uint32_t);\nvoid unit_0010(Cpu &c,std::uint32_t e,std::uint32_t d){if(e==276){music_constructor_body(c,0,d);return;}if(e==213){c.pc=c.r[31].w[0];return;}if(e==255){c.pc=0x765428;return;}')
    source+=wrap('music_constructor',part((GENERATED/'unit_0010.cpp').read_text(),0x142ca8,0x142d04))
    source+=wrap('music_constructor_body',part((GENERATED/'unit_0010.cpp').read_text(),0x142d70,0x142dfc))
    source+=wrap('extra_selector_call',part(extra.decode(),0x2d429c,0x2d42b4))
    source+=wrap('save_overwrite_popup',part((GENERATED/'unit_0082.cpp').read_text(),0x309934,0x309984))
    source+=wrap('install_confirmation_call',part((out/'unit_0084.cpp').read_text(),0x3120bc,0x3120cc))
    source+=wrap('install_recipe_list',part((GENERATED/'unit_0086.cpp').read_text(),0x31add8,0x31adf4))
    source+=wrap('install_slot_selector',part((GENERATED/'unit_0087.cpp').read_text(),0x31cd18,0x31cda4))
    source+=wrap('install_slot_hide',part((GENERATED/'unit_0087.cpp').read_text(),0x31d24c,0x31d28c))
    source+=wrap('install_number_selector',part((out/'unit_008A.cpp').read_text(),0x32b938,0x32b970))

    # Grathnode: actual category selector, list selector, outer update and full draw.
    # Item list building, description updates and renderer endpoints are capture-only.
    source=source.replace('using namespace ps2;', 'using namespace ps2;\nbool grath_capture=false;unsigned grath_draw_calls=0;\n',1)
    def grath_adapt(before,after):
        nonlocal source
        assert source.count(before)==1
        source=source.replace(before,after,1)
    grath_adapt('void unit_0007(Cpu &c,std::uint32_t e,std::uint32_t d){',
        'void grath_template_bind(Cpu&,std::uint32_t,std::uint32_t);void popup_initialize(Cpu&,std::uint32_t,std::uint32_t);void grath_selector_construct(Cpu&,std::uint32_t,std::uint32_t);void grath_selector_disable(Cpu&,std::uint32_t,std::uint32_t);\nvoid unit_0007(Cpu &c,std::uint32_t e,std::uint32_t d){if(grath_capture){if(e==127){popup_initialize(c,0,d);return;}if(e==129){grath_selector_construct(c,0,d);return;}if(e==166){grath_selector_disable(c,0,d);return;}if(e==104){grath_template_bind(c,0,d);return;}if(e==125||e==116){c.pc=c.r[31].w[0];return;}}')
    grath_adapt('void unit_0071(Cpu&c,std::uint32_t e,std::uint32_t d){',
        'void grath_category_update(Cpu&,std::uint32_t,std::uint32_t);void grath_category_get(Cpu&,std::uint32_t,std::uint32_t);\nvoid unit_0071(Cpu&c,std::uint32_t e,std::uint32_t d){if(grath_capture){if(e==54){grath_category_update(c,0,d);return;}if(e==75){grath_category_get(c,0,d);return;}if(e==56||e==213){++grath_draw_calls;c.pc=c.r[31].w[0];return;}}')
    grath_adapt('void unit_0087(Cpu&c,std::uint32_t e,std::uint32_t d){',
        'void unit_0087(Cpu&c,std::uint32_t e,std::uint32_t d){if(grath_capture&&(e==164||e==192||e==173)){if(e==173)++grath_draw_calls;c.pc=c.r[31].w[0];return;}')
    grath_adapt('void unit_006F(Cpu&c,std::uint32_t e,std::uint32_t d){',
        'void unit_006F(Cpu&c,std::uint32_t e,std::uint32_t d){if(grath_capture&&e==469){++grath_draw_calls;c.pc=c.r[31].w[0];return;}')
    grath_adapt('void unit_0004(Cpu &c,std::uint32_t e,std::uint32_t){',
        'void unit_0004(Cpu &c,std::uint32_t e,std::uint32_t){if(grath_capture&&e==264){++grath_draw_calls;c.pc=c.r[31].w[0];return;}')
    grath_adapt('void unit_000D(Cpu&c,std::uint32_t e,std::uint32_t d){',
        'void unit_000D(Cpu&c,std::uint32_t e,std::uint32_t d){if(grath_capture&&e==91){++grath_draw_calls;c.pc=c.r[31].w[0];return;}')
    source+='void install_recipe_list(Cpu&,std::uint32_t,std::uint32_t);\nvoid unit_0086(Cpu&c,std::uint32_t e,std::uint32_t d){if(!grath_capture)throw std::runtime_error("unexpected Grathnode list endpoint");if(e==319){install_recipe_list(c,0,d);return;}if(e==424||e==327||e==321){if(e==321)++grath_draw_calls;c.pc=c.r[31].w[0];return;}throw std::runtime_error("unknown Grathnode list endpoint");}\n'
    for name,unit,lo,hi in [
        ('grath_category_activate','unit_0071.cpp',0x2c4410,0x2c44b0),
        ('grath_category_update','unit_0071.cpp',0x2c44b0,0x2c44cc),
        ('grath_category_get','unit_0071.cpp',0x2c47fc,0x2c4804),
        ('grath_selector_construct','unit_0007.cpp',0x11e7ac,0x11e7f8),
        ('grath_template_bind','unit_0007.cpp',0x11e34c,0x11e3ac),
        ('grath_selector_disable','unit_0007.cpp',0x11f540,0x11f63c),
        ('grath_update','unit_0075.cpp',0x2d66f0,0x2d685c),
        ('grath_draw','unit_0075.cpp',0x2d663c,0x2d66b4),
    ]:source+=wrap(name,part((out/unit).read_text(),lo,hi))
    # Reyvateil root: actual popup init/bind/update and complete draw/image path.
    # Actor resources, statistic helpers and nested menu execution are capture-only.
    source=source.replace('using namespace ps2;', 'using namespace ps2;\nbool reyv_capture=false,reyv_assert_child_suspended=false,reyv_hold_stage4=false;bool reyv_lease_active();unsigned reyv_available=7,reyv_child_calls=0,reyv_next_stage=0,reyv_details=2,reyv_song_calls=0,reyv_song_actor=99;\n',1)
    grath_adapt('void unit_006F(Cpu&c,std::uint32_t e,std::uint32_t d){',
        'void reyv_popup_draw(Cpu&,std::uint32_t,std::uint32_t);\nvoid unit_006F(Cpu&c,std::uint32_t e,std::uint32_t d){if(reyv_capture&&e==276){reyv_popup_draw(c,0,d);return;}if(reyv_capture&&(e==469||e==472||e==476||e==487)){c.pc=c.r[31].w[0];return;}')
    grath_adapt('void unit_0071(Cpu&c,std::uint32_t e,std::uint32_t d){',
        'void unit_0071(Cpu&c,std::uint32_t e,std::uint32_t d){if(reyv_capture&&(e==211||e==213||e==21)){c.pc=c.r[31].w[0];return;}')
    grath_adapt('void unit_0007(Cpu &c,std::uint32_t e,std::uint32_t d){',
        'void unit_0007(Cpu &c,std::uint32_t e,std::uint32_t d){if(reyv_capture&&(e==104||e==125||e==106||e==116||e==117||e==118)){c.pc=c.r[31].w[0];return;}')
    grath_adapt('void unit_0010(Cpu &c,std::uint32_t e,std::uint32_t d){',
        'void unit_0010(Cpu &c,std::uint32_t e,std::uint32_t d){if(reyv_capture&&e==239){c.pc=c.r[31].w[0];return;}')
    grath_adapt('void unit_000F(Cpu &c,std::uint32_t e,std::uint32_t d){',
        'void unit_000F(Cpu &c,std::uint32_t e,std::uint32_t d){if(reyv_capture&&e==124){if(reyv_assert_child_suspended&&reyv_lease_active())throw std::runtime_error("Reyvateil nested destination retained lease");++reyv_child_calls;reyv_next_stage=c.r[5].w[0];if(reyv_hold_stage4&&reyv_next_stage==4){c.pc=0x13cc38;return;}c.pc=c.r[31].w[0];return;}')
    grath_adapt('void unit_000F(Cpu &c,std::uint32_t e,std::uint32_t d){','void reyv_popup_fade(Cpu&,std::uint32_t,std::uint32_t);\nvoid unit_000F(Cpu &c,std::uint32_t e,std::uint32_t d){if(reyv_capture&&e==158){reyv_popup_fade(c,0,d);return;}')
    grath_adapt('void unit_0007(Cpu &c,std::uint32_t e,std::uint32_t d){','void unit_0007(Cpu &c,std::uint32_t e,std::uint32_t d){if(reyv_capture&&e==81){st16(c.r[4].w[0]+2,0);st16(c.r[4].w[0]+6,15);c.pc=c.r[31].w[0];return;}if(reyv_capture&&e==98){c.pc=c.r[31].w[0];return;}')
    grath_adapt('void unit_0004(Cpu &c,std::uint32_t e,std::uint32_t){','void unit_0004(Cpu &c,std::uint32_t e,std::uint32_t){if(reyv_capture&&(e==263||e==255)){c.pc=c.r[31].w[0];return;}')
    grath_adapt('void unit_0072(Cpu&c,std::uint32_t e,std::uint32_t d){','void unit_0072(Cpu&c,std::uint32_t e,std::uint32_t d){if(reyv_capture&&e==361){if(reyv_assert_child_suspended&&reyv_lease_active())throw std::runtime_error("Reyvateil Song Magic destination retained lease");++reyv_song_calls;reyv_song_actor=c.r[4].w[0];c.pc=c.r[31].w[0];return;}')
    grath_adapt('void unit_0071(Cpu&c,std::uint32_t e,std::uint32_t d){','void reyv_actor_bind(Cpu&,std::uint32_t,std::uint32_t);void reyv_actor_visibility(Cpu&,std::uint32_t,std::uint32_t);\nvoid unit_0071(Cpu&c,std::uint32_t e,std::uint32_t d){if(reyv_capture&&e==14){reyv_actor_bind(c,0,d);return;}if(reyv_capture&&e==29){reyv_actor_visibility(c,0,d);return;}')
    source+=wrap('reyv_actor_bind',part((out/'unit_0071.cpp').read_text(),0x2c40fc,0x2c4178))
    source+=wrap('reyv_actor_visibility',part((out/'unit_0071.cpp').read_text(),0x2c4270,0x2c42b8))
    source+=wrap('reyv_popup_draw',part((out/'unit_006F.cpp').read_text(),0x2bec78,0x2bee40))
    source+=wrap('reyv_popup_fade',part(orig,0x13d27c,0x13d4bc))
    source+='''
void unit_0021(Cpu&c,std::uint32_t e,std::uint32_t){if(!reyv_capture)throw std::runtime_error("unselected Cards game-data edge");unsigned id=c.r[4].w[0],i=id==1?0:id==2?1:id==7?2:99;if(i==99)throw std::runtime_error("Reyvateil actor ID");if(e==377)c.r[2].w[0]=(reyv_available>>i)&1;else if(e==236)c.r[2].w[0]=0x1300000+256*id;else throw std::runtime_error("Reyvateil actor endpoint");c.pc=c.r[31].w[0];}
void unit_0022(Cpu&c,std::uint32_t e,std::uint32_t){if(!reyv_capture||e!=374)throw std::runtime_error("Reyvateil stat endpoint");c.f[0]=0x3f800000;c.pc=c.r[31].w[0];}
void unit_0075(Cpu&c,std::uint32_t e,std::uint32_t){if(!reyv_capture)throw std::runtime_error("Reyvateil helper capture");if(e==54||e==57){st32(c.r[5].w[0],e);st32(c.r[6].w[0],e+1);}else if(e==103)set32(c.r[2],reyv_details);else if(e==60||e==210)c.r[2].w[0]=7;else if(e!=222&&e!=218&&e!=247)throw std::runtime_error("Reyvateil local helper");c.pc=c.r[31].w[0];}
'''
    for name,lo,hi in [('reyv_initialize',0x2d4c8c,0x2d4dec),('reyv_update',0x2d4dec,0x2d4f18),('reyv_draw',0x2d4928,0x2d4b7c),('reyv_child_initialize',0x2d4f18,0x2d4fe8),('reyv_child_update',0x2d4fe8,0x2d5110),('reyv_child_resume',0x2d50b0,0x2d5110),('reyv_stage4_initialize',0x2d55bc,0x2d5668),('reyv_stage4_update',0x2d5668,0x2d56bc)]:
        source+=wrap(name,part((out/'unit_0075.cpp').read_text(),lo,hi))
    # Execute the instrumented field consumer and the stock left-stick/D-pad
    # classifier together. Only the underlying libm arithmetic and the sweep
    # endpoint are fixture boundaries; the retail magnitude test is not stubbed.
    field=(out/'unit_0030.cpp').read_text()
    field_math=(GENERATED/'unit_0002.cpp').read_bytes()
    assert hashlib.sha256(field_math).hexdigest()=='14e4a1d45e66ec1df1aef4c3e7e66c874e1c5160f15ec4a9a070a81eac49acc5'
    source=source.replace('void unit_0002(Cpu&c,std::uint32_t e,std::uint32_t){',
        'void field_stick_measure(Cpu&,std::uint32_t,std::uint32_t);\nvoid unit_0002(Cpu&c,std::uint32_t e,std::uint32_t d){if(e==52){field_stick_measure(c,0,d);return;}')
    source+='''
#include <cmath>
namespace ps2 { void slow_st128(std::uint32_t,const Reg128&){throw std::runtime_error("unexpected field vector MMIO");} }
void unit_0028(Cpu&,std::uint32_t,std::uint32_t){throw std::runtime_error("fixture crossed field sweep boundary");}
void unit_00B2(Cpu&c,std::uint32_t entry,std::uint32_t){
    const double x=std::bit_cast<double>(c.r[4].d[0]),y=std::bit_cast<double>(c.r[5].d[0]);
    if(entry==296)c.r[2].d[0]=std::bit_cast<std::uint64_t>(std::atan2(x,y));
    else if(entry==299)c.r[2].d[0]=std::bit_cast<std::uint64_t>(std::sqrt(x));
    else throw std::runtime_error("unexpected field libm call");
    c.pc=c.r[31].w[0];
}
void unit_00B4(Cpu&c,std::uint32_t entry,std::uint32_t){
    const double x=std::bit_cast<double>(c.r[4].d[0]),y=std::bit_cast<double>(c.r[5].d[0]);
    if(entry==175)c.r[2].d[0]=std::bit_cast<std::uint64_t>(double(c.r[4].sw[0]));
    else if(entry==153)c.r[2].d[0]=std::bit_cast<std::uint64_t>(x*y);
    else if(entry==180)set32(c.r[2],static_cast<std::int32_t>(x));
    else if(entry==188)c.r[2].d[0]=static_cast<std::uint32_t>(x);
    else throw std::runtime_error("unexpected field libgcc call");
    c.pc=c.r[31].w[0];
}
'''
    source+=wrap('field_stick_measure',part(field_math.decode(),0x1085e8,0x1086ac))
    source+=wrap('field_stock_pad',part(field,0x1c1988,0x1c1f70))
    source+=wrap('field_stock_move',part(field,0x1c1548,0x1c15a4)+'L_001C16B0:\n    c.pc=0x1c16b0;\n')
    slices=tmp_path/'actual-slices.cpp';slices.write_text(source)
    harness=old.HARNESS[:old.HARNESS.index('int main(')]
    harness=harness.replace('desktop_input::PointerBridge transport;','auto &transport=desktop_input::pointer_bridge();')
    harness+='#include "at1_desktop_pointer.hpp"\n#include <thread>\n'
    # Existing source-certified fixture initializers with only the storage adapter
    # changed from private vectors to actual ps2::g_ram. Proven bridge tests retain
    # the full admission matrix; this test covers the new owner/scheduler seam.
    for name,fixture,start,end in [
        ('mf',craft.HARNESS,'constexpr unsigned titles','Event event('),
        ('ef',evd.HARNESS,'void fixture()','Event event('),
    ]:
        body=fixture[fixture.index(start):fixture.index(end)]
        body=body.replace('binding.mode=mode;','')
        body=body.replace('std::fill(ram.begin(),ram.end(),0);','')
        constants=('constexpr unsigned N=0x1800000,DS=N-96,IS=N-16,T=0x417c30;' if name=='mf' else
                   'constexpr unsigned D=0x1200000,M=D+0x53f0,SP=0x1d00000,T=0x73b2e0;')
        harness+='namespace '+name+'{'+constants+'\nvoid w16(unsigned a,unsigned v){ps2::st16(a,v);}\nvoid w32(unsigned a,unsigned v){ps2::st32(a,v);}\n'+body+'}\n'
    harness+='constexpr unsigned keyboard_hook_pcs[] = {'+','.join(hex(pc) for sites in menu_keyboard.SITES.values() for pc in sites)+'};\n'
    harness+=(ROOT/'tests/input/desktop_pointer_fixture.cpp').read_text()
    cpp=tmp_path/'coordinator.cpp';cpp.write_text(harness)
    image=bytearray(32*1024*1024);image[0x100000:0x100000+9938616]=data[0x1000:0x1000+9938616]
    ramfile=tmp_path/'ram.bin';ramfile.write_bytes(image)
    binary=tmp_path/'coordinator'
    flags = ['-std=c++20','-O1','-Wall','-Wextra','-Werror','-Wno-unused-label','-Wno-unused-parameter','-pthread',*inc]
    sources = [*[ROOT/'native'/n for n in ['at1_pointer.cpp','at1_pointer_runtime.cpp','at1_crafting_pointer.cpp','at1_dialogue_pointer.cpp','at1_recipe_pointer.cpp','at1_items_pointer.cpp','at1_items_categories.cpp','at1_items_confirmation.cpp','at1_items_target.cpp','at1_shop_pointer.cpp','at1_battle_pointer.cpp','at1_input_prompts.cpp','at1_desktop_pointer.cpp','at1_system_menu.cpp','at1_widescreen.cpp']],
               cpp, slices]

    def compile_source(src):
        obj = tmp_path / (src.stem + '.o')
        checked([cxx, *flags, '-c', src, '-o', obj])
        return obj

    with ThreadPoolExecutor(max_workers=2) as pool:
        objects = list(pool.map(compile_source, sources))
    checked([cxx, '-pthread', *objects, '-o', binary])
    assert 'unified desktop coordinator PASS' in checked([binary,ramfile])
    assert 'dialogue side ACK PASS' in checked([binary,ramfile,'dialogue-side'])
    assert 'source field input PASS' in checked([binary,ramfile,'field'])
    assert 'menu dispatch refusal PASS' in checked([binary,ramfile,'dispatch'])
    assert 'wide field menu artwork PASS' in checked([binary,ramfile,'menu-art',ELF])







