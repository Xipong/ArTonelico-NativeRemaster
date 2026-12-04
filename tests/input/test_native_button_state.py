"""Native button lifecycle and dialogue click ownership without the game."""
from pathlib import Path
import os,shlex,subprocess
ROOT=Path(__file__).resolve().parents[2]
def test_original_button_lifecycle_parity(tmp_path):
    exe=tmp_path/'button-state'
    subprocess.run([*shlex.split(os.environ.get('CXX','g++')),'-std=c++20','-O1','-Wall','-Wextra','-Werror','-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie','-I'+str(ROOT/'upstream/runtime/host'),'-I'+str(ROOT/'upstream/runtime/runtime/include'),str(ROOT/'tests/input/native_button_state.cpp'),'-o',str(exe)],check=True,timeout=30)
    subprocess.run([str(exe)],check=True,timeout=15,env={**os.environ,'ASAN_OPTIONS':'detect_leaks=0'})

def test_dialogue_click_respects_owner_and_tick(tmp_path):
    import pytest
    if not os.environ.get('SDL2_INCLUDE_DIR'):
        pytest.skip('SDL2_INCLUDE_DIR required for actual host regression')
    exe=tmp_path/'sdl-button-state'
    subprocess.run([*shlex.split(os.environ.get('CXX','g++')),'-std=c++20','-O1','-Wall','-Wextra','-Werror','-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie','-I'+os.environ['SDL2_INCLUDE_DIR'],'-I'+str(ROOT/'native'),'-I'+str(ROOT/'upstream/runtime/host'),'-I'+str(ROOT/'upstream/runtime/runtime/include'),str(ROOT/'tests/input/native_button_state_sdl.cpp'),str(ROOT/'upstream/runtime/host/keymap.cpp'),os.environ.get('SDL2_LIBRARY','-lSDL2'),'-o',str(exe)],check=True,timeout=60)
    subprocess.run([str(exe)],check=True,timeout=15,env={**os.environ,'ASAN_OPTIONS':'detect_leaks=0'})
