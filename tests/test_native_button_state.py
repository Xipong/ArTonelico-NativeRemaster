"""Pure native button lifecycle parity; no game or render execution."""
from pathlib import Path
import os,shlex,subprocess
ROOT=Path(__file__).resolve().parents[1]
def test_original_button_lifecycle_parity(tmp_path):
    exe=tmp_path/'button-state'
    subprocess.run([*shlex.split(os.environ.get('CXX','g++')),'-std=c++20','-O1','-Wall','-Wextra','-Werror','-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie','-I'+str(ROOT/'upstream/runtime/host'),'-I'+str(ROOT/'upstream/runtime/runtime/include'),str(ROOT/'tests/native_button_state.cpp'),'-o',str(exe)],check=True,timeout=30)
    result=subprocess.run([str(exe)],check=True,capture_output=True,text=True,timeout=15,env={**os.environ,'ASAN_OPTIONS':'detect_leaks=0'})
    assert '1111111 exhaustive lifecycle states' in result.stdout

def test_isolated_standard_only_header(tmp_path):
    import shutil
    shutil.copyfile(ROOT/'upstream/runtime/host/native_button_state.hpp',tmp_path/'native_button_state.hpp')
    source=tmp_path/'isolated.cpp';source.write_text('#include "native_button_state.hpp"\nint main(){desktop_input::ButtonState b;b.press(true);b.release();return !(b.sample(4)&&b.sample(4)&&!b.sample(5));}\n')
    exe=tmp_path/'isolated'
    subprocess.run([*shlex.split(os.environ.get('CXX','g++')),'-std=c++20','-Wall','-Wextra','-Werror',str(source),'-o',str(exe)],cwd=tmp_path,check=True,timeout=30)
    subprocess.run([str(exe)],check=True,timeout=10)

def test_actual_sdl_state_parity(tmp_path):
    import pytest
    if not os.environ.get('SDL2_INCLUDE_DIR'):
        pytest.skip('SDL2_INCLUDE_DIR required for actual host regression')
    exe=tmp_path/'sdl-button-state'
    subprocess.run([*shlex.split(os.environ.get('CXX','g++')),'-std=c++20','-O1','-Wall','-Wextra','-Werror','-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie','-I'+os.environ['SDL2_INCLUDE_DIR'],'-I'+str(ROOT/'upstream/runtime/host'),'-I'+str(ROOT/'upstream/runtime/runtime/include'),str(ROOT/'tests/native_button_state_sdl.cpp'),str(ROOT/'upstream/runtime/host/keymap.cpp'),os.environ.get('SDL2_LIBRARY','-lSDL2'),'-o',str(exe)],check=True,timeout=60)
    result=subprocess.run([str(exe)],check=True,capture_output=True,text=True,timeout=15,env={**os.environ,'ASAN_OPTIONS':'detect_leaks=0'})
    assert 'actual SDL lifecycle parity 100000 samples' in result.stdout
