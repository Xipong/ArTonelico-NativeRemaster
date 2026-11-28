"""SDL backend decoding behavior against the captured event contract."""
from pathlib import Path
import os,shlex,subprocess,shutil
import pytest
ROOT=Path(__file__).resolve().parents[2]

def test_isolated_sdl_event_parity(tmp_path):
    if not os.environ.get('SDL2_INCLUDE_DIR'):pytest.skip('SDL2_INCLUDE_DIR required')
    for name in ('sdl_input_events.hpp','keymap.hpp'):
        shutil.copyfile(ROOT/'upstream/runtime/host'/name,tmp_path/name)
    exe=tmp_path/'events'
    subprocess.run([*shlex.split(os.environ.get('CXX','g++')),'-std=c++20','-O1','-Wall','-Wextra','-Werror','-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie','-I'+str(tmp_path),'-I'+os.environ['SDL2_INCLUDE_DIR'],str(ROOT/'tests/input/sdl_input_events.cpp'),os.environ.get('SDL2_LIBRARY','-lSDL2'),'-o',str(exe)],check=True,timeout=45)
    subprocess.run([str(exe)],check=True,timeout=20,env={**os.environ,'ASAN_OPTIONS':'detect_leaks=0','SDL_VIDEODRIVER':'dummy'})
