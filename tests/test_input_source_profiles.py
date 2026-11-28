"""Standalone build tool imports and provenance of the adjacent manifest."""
from pathlib import Path
import sys
ROOT=Path(__file__).resolve().parents[1]


def test_absolute_build_import_without_sibling_search_path(tmp_path):
    import subprocess
    script=ROOT/'tools/build_windows.py'
    code='import importlib.util; s=importlib.util.spec_from_file_location("isolated_build",'+repr(str(script))+');m=importlib.util.module_from_spec(s);s.loader.exec_module(m);assert m.RECIPE_DESKTOP_NATIVE_SOURCES'
    subprocess.run([sys.executable,'-I','-c',code],cwd=tmp_path,check=True,timeout=15)


def test_missing_helper_is_not_silently_accepted(tmp_path):
    import subprocess
    script=tmp_path/'build_windows.py';script.write_bytes((ROOT/'tools/build_windows.py').read_bytes())
    result=subprocess.run([sys.executable,'-I',str(script),'--help'],capture_output=True,text=True,timeout=15)
    assert result.returncode!=0 and 'native source mapping helper missing/symlink' in result.stderr
    mapping=tmp_path/'native_sources.py'
    mapping.symlink_to(ROOT/'tools/native_sources.py')
    linked=subprocess.run([sys.executable,'-I',str(script),'--help'],capture_output=True,text=True,timeout=15)
    assert linked.returncode!=0 and 'native source mapping helper missing/symlink' in linked.stderr
    mapping.unlink()
    mapping.write_bytes((ROOT/'tools/native_sources.py').read_bytes())
    missing=subprocess.run([sys.executable,'-I',str(script),'--help'],capture_output=True,text=True,timeout=15)
    assert missing.returncode!=0 and 'input source profile helper missing/symlink' in missing.stderr
    (tmp_path/'input_source_profiles.py').symlink_to(ROOT/'tools/input_source_profiles.py')
    linked=subprocess.run([sys.executable,'-I',str(script),'--help'],capture_output=True,text=True,timeout=15)
    assert linked.returncode!=0 and 'input source profile helper missing/symlink' in linked.stderr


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
