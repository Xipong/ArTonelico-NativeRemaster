"""Inventory parity, not new runtime admission or translation-unit migration."""
from pathlib import Path
import sys
ROOT=Path(__file__).resolve().parents[1]
sys.path.insert(0,str(ROOT/'tools'))
import input_source_profiles as profiles
import instrument_pointer_units as pointer
import build_windows as build


def test_all_current_receipt_and_staged_profiles():
    assert profiles.EVD_SOURCES==pointer.EVD_SOURCES
    assert profiles.DESKTOP_SOURCES==pointer.DESKTOP_SOURCES
    assert list(profiles.staged_sources('evd').items())==list(build.POINTER_NATIVE_SOURCES.items())
    assert list(profiles.staged_sources('desktop').items())==list(build.DESKTOP_NATIVE_SOURCES.items())
    assert list(profiles.staged_sources('recipe_desktop').items())==list(build.RECIPE_DESKTOP_NATIVE_SOURCES.items())
    assert list(profiles.staged_sources('battle_module').items())==list(build.BATTLE_NATIVE_SOURCES.items())
    assert profiles.RECIPE_MODULE==('at1_recipe_pointer.hpp','at1_recipe_pointer.cpp')
    assert profiles.BATTLE_MODULE==('at1_battle_pointer.hpp','at1_battle_pointer.cpp')
    assert profiles.RECIPE_DESKTOP_SOURCES==tuple(dict.fromkeys(pointer.DESKTOP_SOURCES+(
        'native/at1_recipe_pointer.hpp','native/at1_recipe_pointer.cpp',
        'native/at1_items_pointer.hpp','native/at1_items_pointer.cpp',
        'native/at1_items_target.hpp','native/at1_items_target.cpp',
        'native/at1_shop_pointer.hpp','native/at1_shop_pointer.cpp')))
    for profile,sources in profiles.SOURCE_PROFILES.items():
        assert len(sources)==len(set(sources))
        assert set(profiles.staged_sources(profile))==set(sources)
        first=profiles.staged_sources(profile);first.clear()
        assert profiles.staged_sources(profile) # caller mutations cannot alter contract


def test_exact_pre_refactor_ordered_inventory():
    import json
    legacy=json.loads((ROOT/'tests/input_source_profiles_legacy.json').read_text())
    # New native media/field consumers extend desktop receipts; the original
    # relative ordering still applies to the established source inventory.
    field = {'native/at1_field_pointer.hpp', 'native/at1_field_grid.hpp',
             'native/at1_field_floor_picker.hpp'}
    added = {'native/at1_source_media.hpp', 'native/at1_ui_coordinates.hpp'} | field
    assert {n:[p for p in v if p not in added] for n,v in profiles.SOURCE_PROFILES.items()}==legacy['producer']
    assert {n:[list(item) for item in profiles.staged_sources(n).items() if item[0] not in added] for n in profiles.SOURCE_PROFILES}==legacy['staged']
    for name in ('desktop', 'recipe_desktop'):
        assert profiles.staged_sources(name)['native/at1_source_media.hpp']=='runtime/include/at1_source_media.hpp'
        assert all(profiles.staged_sources(name)[entry]=='runtime/include/'+Path(entry).name
                   for entry in field)
    assert not field.intersection(profiles.staged_sources('evd'))


def test_absolute_build_import_without_sibling_search_path(tmp_path):
    import subprocess
    script=ROOT/'tools/build_windows.py'
    code='import importlib.util; s=importlib.util.spec_from_file_location("isolated_build",'+repr(str(script))+');m=importlib.util.module_from_spec(s);s.loader.exec_module(m);assert m.RECIPE_DESKTOP_NATIVE_SOURCES'
    subprocess.run([sys.executable,'-I','-c',code],cwd=tmp_path,check=True,timeout=15)


def test_missing_helper_is_not_silently_accepted(tmp_path):
    import subprocess
    script=tmp_path/'build_windows.py';script.write_bytes((ROOT/'tools/build_windows.py').read_bytes())
    result=subprocess.run([sys.executable,'-I',str(script),'--help'],capture_output=True,text=True,timeout=15)
    assert result.returncode!=0 and 'input source profile helper missing/symlink' in result.stderr


def test_absolute_pointer_import_without_sibling_search_path(tmp_path):
    import subprocess
    script=ROOT/'tools/instrument_pointer_units.py'
    code='import importlib.util,sys; before=list(sys.path); s=importlib.util.spec_from_file_location("isolated_pointer",'+repr(str(script))+');m=importlib.util.module_from_spec(s);s.loader.exec_module(m);assert m.DESKTOP_SOURCES and m.EVD_SOURCES;assert sys.path==before'
    subprocess.run([sys.executable,'-I','-c',code],cwd=tmp_path,check=True,timeout=15)


def test_pointer_requires_real_adjacent_profile_helper(tmp_path):
    import subprocess
    script=tmp_path/'instrument_pointer_units.py';script.write_bytes((ROOT/'tools/instrument_pointer_units.py').read_bytes())
    code='import importlib.util; s=importlib.util.spec_from_file_location("isolated_pointer",'+repr(str(script))+');m=importlib.util.module_from_spec(s);s.loader.exec_module(m)'
    missing=subprocess.run([sys.executable,'-I','-c',code],cwd=tmp_path,capture_output=True,text=True)
    assert missing.returncode!=0 and 'input source profile helper missing/symlink' in missing.stderr
    (tmp_path/'input_source_profiles.py').symlink_to(ROOT/'tools/input_source_profiles.py')
    linked=subprocess.run([sys.executable,'-I','-c',code],cwd=tmp_path,capture_output=True,text=True)
    assert linked.returncode!=0 and 'input source profile helper missing/symlink' in linked.stderr


def test_producer_specs_with_only_preexisting_dependencies(tmp_path):
    import subprocess
    tools=ROOT/'tools'
    # Before the manifest, recipe/battle/menu already imported fastboot. Supply
    # that actual module explicitly; do not add tools to the module search path.
    code="""import importlib.util,sys,types
from pathlib import Path
tools=Path(TOOLS)
before=list(sys.path)
def load(name):
    s=importlib.util.spec_from_file_location(name,tools/(name+'.py'));m=importlib.util.module_from_spec(s);s.loader.exec_module(m);return m
sys.modules['instrument_fastboot_units']=load('instrument_fastboot_units')
# A cached unrelated module must not replace the adjacent current manifest.
sys.modules['input_source_profiles']=types.ModuleType('input_source_profiles')
pointer=load('instrument_pointer_units');sys.modules['instrument_pointer_units']=pointer
recipe=load('instrument_recipe_pointer_units');battle=load('instrument_battle_pointer_units');menu=load('instrument_menu_keyboard_units')
assert pointer.DESKTOP_SOURCES and recipe.RECIPE_MODULE and battle.BATTLE_MODULE
assert tuple(recipe.RECIPE_DESKTOP_SOURCES)==pointer.DESKTOP_SOURCES
assert sys.path==before
assert not any(n.startswith('_at1_') for n in sys.modules)
""".replace('TOOLS',repr(str(tools)))
    subprocess.run([sys.executable,'-I','-c',code],cwd=tmp_path,check=True,timeout=15)
