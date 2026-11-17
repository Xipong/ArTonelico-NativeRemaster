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
    assert {n:list(v) for n,v in profiles.SOURCE_PROFILES.items()}==legacy['producer']
    assert {n:[list(item) for item in profiles.staged_sources(n).items()] for n in profiles.SOURCE_PROFILES}==legacy['staged']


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
