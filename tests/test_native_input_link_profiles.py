"""Exact pre-extraction command oracle; this test does not compile the fixture."""
import os
from pathlib import Path
from unittest.mock import patch
import pytest
import test_native_pc_mouse as runner
from native_input_link_profiles import PC_MOUSE_LINK_MODULES

# Frozen from published test_native_pc_mouse.py at e54571ec, Git blob
# 9cd18df8295f238a28607008498cf37745b039f0. Do not derive from the new profile.
ORIGINAL_MODULES = (
    'at1_pointer', 'at1_pointer_runtime', 'at1_dialogue_pointer',
    'at1_crafting_pointer', 'at1_recipe_pointer', 'at1_items_pointer',
    'at1_items_categories', 'at1_items_confirmation', 'at1_items_target',
    'at1_shop_pointer', 'at1_battle_pointer', 'at1_input_prompts',
)

@pytest.mark.parametrize('sdl',[False,True])
@pytest.mark.parametrize('sanitize',[False,True])
def test_full_original_command_parity(sdl,sanitize,tmp_path):
    environment={'CXX':'g++ -mavx2'}
    if sdl: environment.update(AT1_PC_WHEEL_SDL='1',SDL2_INCLUDE_DIR='/opt/sdl headers',SDL2_LIBRARY='/opt/libSDL2.so')
    if sanitize: environment['AT1_PC_MOUSE_SANITIZE']='1'
    class Directory:
        def __enter__(self):return str(tmp_path)
        def __exit__(self,*args):return False
    with patch.dict(os.environ,environment,clear=True), patch.object(runner.tempfile,'TemporaryDirectory',return_value=Directory()), patch.object(runner.subprocess,'run') as run:
        runner.NativePcMouse('test_presented_pc_row_consumer').test_presented_pc_row_consumer()
    root=runner.ROOT
    binary=str(tmp_path/'native-pc-mouse')
    expected=['g++','-mavx2','-std=c++20','-O1','-g','-Wall','-Wextra','-Werror','-Wno-misleading-indentation','-ffunction-sections','-fdata-sections','-Wl,--gc-sections','-pthread',
              '-I'+str(root/'native'),'-I'+str(root/'upstream/runtime/runtime/include'),'-I'+str(root/'upstream/runtime/host'),str(root/'tests/native_pc_mouse_cpu.cpp')]
    expected += [str(root/'native'/(name+'.cpp')) for name in ORIGINAL_MODULES]
    if sdl: expected += [str(root/'upstream/runtime/host/keymap.cpp'),'-DAT1_PC_WHEEL_SDL','-I/opt/sdl headers','/opt/libSDL2.so']
    if sanitize: expected += ['-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie']
    expected += ['-o',binary]
    assert len(run.call_args_list)==2
    assert run.call_args_list[0].args==(expected,)
    assert run.call_args_list[0].kwargs=={'check':True,'timeout':180}
    assert run.call_args_list[1].args==([binary],)
    assert run.call_args_list[1].kwargs=={'check':True,'timeout':30}
    assert PC_MOUSE_LINK_MODULES==ORIGINAL_MODULES
    assert len(set(PC_MOUSE_LINK_MODULES))==len(PC_MOUSE_LINK_MODULES)
    assert 'at1_desktop_pointer' not in PC_MOUSE_LINK_MODULES
    assert 'at1_system_menu' not in PC_MOUSE_LINK_MODULES


def test_standalone_runner_import_without_test_search_path(tmp_path):
    import subprocess,sys
    script=Path(runner.__file__).resolve()
    code='import importlib.util,sys;before=list(sys.path);s=importlib.util.spec_from_file_location("isolated_runner",'+repr(str(script))+');m=importlib.util.module_from_spec(s);s.loader.exec_module(m);assert len(m.PC_MOUSE_LINK_MODULES)==12;assert sys.path==before;assert "_native_pc_mouse_link_profile" not in sys.modules'
    subprocess.run([sys.executable,'-I','-c',code],cwd=tmp_path,check=True,timeout=15)


def test_standalone_runner_missing_profile_fails_clearly(tmp_path):
    import subprocess,sys
    script=tmp_path/'test_native_pc_mouse.py';script.write_bytes(Path(runner.__file__).read_bytes())
    result=subprocess.run([sys.executable,'-I',str(script)],cwd=tmp_path,capture_output=True,text=True,timeout=15)
    assert result.returncode!=0 and 'native input link profile missing/symlink' in result.stderr
