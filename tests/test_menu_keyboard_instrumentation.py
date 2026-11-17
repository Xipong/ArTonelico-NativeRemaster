"""Pinned equipment keyboard transform and desktop build binding, no game build."""
import importlib.util
import os
from pathlib import Path
import sys
import pytest

ROOT=Path(__file__).resolve().parents[1]
PRIVATE=Path(os.environ.get('AT1_PRIVATE_ROOT','/unavailable-private'))
sys.path.insert(0,str(ROOT/'tools'))
import instrument_dialogue_pointer_units as dialogue
import instrument_pointer_units as pointer
import instrument_recipe_pointer_units as recipe
import instrument_menu_keyboard_units as menu
import instrument_battle_pointer_units as battle
import instrument_ui_text_units as ui

@pytest.mark.parametrize('with_recipe',[False,True])
def test_exact_desktop_chain(tmp_path,with_recipe):
    elf=PRIVATE/'retail-files/SLPS_256.04'
    source=PRIVATE/'generated/retail-2f0a3fe2-text-ascii'
    if not elf.is_file() or not source.is_dir():pytest.skip('private source unavailable')
    dialogue.instrument(source,tmp_path/'dialogue',elf)
    pointer.instrument(tmp_path/'dialogue',tmp_path/'pointer',elf,desktop_modal=True)
    source=tmp_path/'pointer'
    if with_recipe:
        recipe.instrument(source,tmp_path/'recipe',elf,desktop_modal=True)
        source=tmp_path/'recipe'
    result=menu.instrument(source,tmp_path/'menu',elf)
    selector=(tmp_path/'menu/unit_0007.cpp').read_text()
    composed=battle.transform_unit('unit_0007.cpp',selector)
    read=f'{pointer.DESKTOP_SESSION}.selector_pressed(c, {pointer.MUTABLE_RAM}, ld32((c.r[15].w[0] - 5584u)))'
    wrapped=f'{battle.SESSION}::scoped_read(c, {read})'
    assert composed.count(wrapped)==1
    assert battle.selector_predecessor(composed)==selector
    assert ui.page_selector_original(composed)==(PRIVATE/'generated/retail-2f0a3fe2-text-ascii/unit_0007.cpp').read_text()
    for old,new in (('0x11edf4u','0x11edf0u'),('0x11ee34u','0x11ee30u')):
        with pytest.raises(ValueError,match='drift'):
            ui.page_selector_original(composed.replace(old,new,1))
    for name in ('native/at1_shop_pointer.hpp','native/at1_shop_pointer.cpp'):
        assert result['adapter_sources'][name]==menu.sha((ROOT/name).read_bytes())
    for bad in (selector+'// foreign complete-unit edit\n',
                selector.replace('5584u','5580u',1),
                selector.replace(pointer.DESKTOP_INCLUDE,'',1)):
        with pytest.raises(ValueError,match='drift'):
            battle.transform_unit('unit_0007.cpp',bad)
    if with_recipe:
        assert '.selector_cancel_pressed(' in composed and composed.count('.shop_quantity_pressed(')==6
        for old,new in (('.selector_cancel_pressed(','.selector_pressed('),
                        ('.shop_quantity_pressed(','.selector_pressed('),
                        ('0x11fa74u','0x11fa78u')):
            assert old in selector
            with pytest.raises(ValueError,match='drift'):
                battle.transform_unit('unit_0007.cpp',selector.replace(old,new,1))
    assert result['desktop_modal'] and result['keyboard_only'] and not result['native_actions_replaced']
    for name,sites in menu.SITES.items():
        original=(source/name).read_text()
        transformed=(tmp_path/'menu'/name).read_text()
        assert transformed.count('.menu_keyboard_observe(')==len(sites)
        for text in [original+'\n',transformed]:
            with pytest.raises(ValueError):menu.transform_unit(name,text)
    # Production applies menu keyboard before UI/System instrumentation. Help
    # shares unit0073, but its complete pinned consumers end before System.
    profile=ui.load_profile()
    raw=PRIVATE/'generated/retail-2f0a3fe2-text-ascii'
    system_sources={f'unit_{unit}.cpp':(raw/f'unit_{unit}.cpp').read_text()
                    for unit in ('0001','0005','0006','0007','0008','000C','0073','00B5')}
    system_sources['unit_0073.cpp']=(tmp_path/'menu/unit_0073.cpp').read_text()
    ui.validate_page_aot(profile,system_sources)
    composed=ui.instrument_page(system_sources['unit_0073.cpp'],profile)
    assert composed.count('.menu_keyboard_observe(')==len(menu.SITES['unit_0073.cpp'])
    assert 'at1_system_menu::mouse_pressed' in composed
    spans={item['name']:item for item in profile.menu_evidence['source_spans']}
    for name in profile.menu_evidence['system_menu']['pc_page']['bodies']:
        span=spans[name]
        if span['unit']!='0073':continue
        begin,end=(f'L_{int(span[key],16):08X}:\n' for key in ('begin','end'))
        before=(raw/'unit_0073.cpp').read_text();after=system_sources['unit_0073.cpp']
        assert before[before.index(begin):before.index(end)]==after[after.index(begin):after.index(end)]
    spec=importlib.util.spec_from_file_location('menu_build_binding',ROOT/'tools/build_windows.py')
    build=importlib.util.module_from_spec(spec);spec.loader.exec_module(build)
    runtime=tmp_path/'runtime'
    for public,staged in build.DESKTOP_NATIVE_SOURCES.items():
        path=runtime/staged;path.parent.mkdir(parents=True,exist_ok=True);path.write_bytes((ROOT/public).read_bytes())
    assert build.validate_pointer_sources(runtime,result)
    code=(ROOT/'tools/build_windows.py').read_text()
    assert code.index("('menu_keyboard', args.pointer_hooks and args.dialogue_pointer_hooks") < code.index("('ui_text', args.ui_text_hooks")
    assert code.index("('recipe_pointer', args.recipe_pointer_hooks") < code.index("('menu_keyboard', args.pointer_hooks and args.dialogue_pointer_hooks") < code.index("('battle_pointer', args.battle_pointer_hooks")
