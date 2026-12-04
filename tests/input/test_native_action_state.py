"""Pure native action resolution parity; no game or render execution."""
from pathlib import Path
import os,shlex,subprocess
ROOT=Path(__file__).resolve().parents[2]
def test_original_action_projection_parity(tmp_path):
    exe=tmp_path/'button-state'
    subprocess.run([*shlex.split(os.environ.get('CXX','g++')),'-std=c++20','-O1','-Wall','-Wextra','-Werror','-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie','-I'+str(ROOT/'native'),'-I'+str(ROOT/'upstream/runtime/host'),'-I'+str(ROOT/'upstream/runtime/runtime/include'),str(ROOT/'tests/input/native_action_state.cpp'),'-o',str(exe)],check=True,timeout=30)
    result=subprocess.run([str(exe)],check=True,capture_output=True,text=True,timeout=15,env={**os.environ,'ASAN_OPTIONS':'detect_leaks=0'})
    assert 'action/projection parity 570912 cases' in result.stdout


def test_actual_sdl_action_projection_parity(tmp_path):
    import pytest
    if not os.environ.get('SDL2_INCLUDE_DIR'):
        pytest.skip('SDL2_INCLUDE_DIR required for actual host regression')
    exe=tmp_path/'sdl-button-state'
    subprocess.run([*shlex.split(os.environ.get('CXX','g++')),'-std=c++20','-O1','-Wall','-Wextra','-Werror','-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie','-I'+os.environ['SDL2_INCLUDE_DIR'],'-I'+str(ROOT/'native'),'-I'+str(ROOT/'upstream/runtime/host'),'-I'+str(ROOT/'upstream/runtime/runtime/include'),str(ROOT/'tests/input/native_action_state_sdl.cpp'),str(ROOT/'upstream/runtime/host/keymap.cpp'),os.environ.get('SDL2_LIBRARY','-lSDL2'),'-o',str(exe)],check=True,timeout=60)
    result=subprocess.run([str(exe)],check=True,capture_output=True,text=True,timeout=15,env={**os.environ,'ASAN_OPTIONS':'detect_leaks=0'})
    assert 'actual SDL action parity 100000 samples' in result.stdout
