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
    assert result['desktop_modal'] and result['keyboard_only'] and not result['native_actions_replaced']
    for name,sites in menu.SITES.items():
        original=(source/name).read_text()
        transformed=(tmp_path/'menu'/name).read_text()
        assert transformed.count('.menu_keyboard_observe(')==len(sites)
        for text in [original+'\n',transformed]:
            with pytest.raises(ValueError):menu.transform_unit(name,text)
    spec=importlib.util.spec_from_file_location('menu_build_binding',ROOT/'tools/build_windows.py')
    build=importlib.util.module_from_spec(spec);spec.loader.exec_module(build)
    runtime=tmp_path/'runtime'
    for public,staged in build.DESKTOP_NATIVE_SOURCES.items():
        path=runtime/staged;path.parent.mkdir(parents=True,exist_ok=True);path.write_bytes((ROOT/public).read_bytes())
    assert build.validate_pointer_sources(runtime,result)
    code=(ROOT/'tools/build_windows.py').read_text()
    assert code.index("('recipe_pointer', args.recipe_pointer_hooks") < code.index("('menu_keyboard', args.pointer_hooks and args.dialogue_pointer_hooks") < code.index("('battle_pointer', args.battle_pointer_hooks")
