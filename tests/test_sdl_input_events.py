"""SDL backend decoding boundary: exact extraction and actual SDL parity."""
from pathlib import Path
import os,shlex,subprocess,shutil
import pytest
ROOT=Path(__file__).resolve().parents[1]

def test_exact_legacy_helper_extraction():
    header=(ROOT/'upstream/runtime/host/sdl_input_events.hpp').read_text()
    legacy=(ROOT/'tests/sdl_input_events_legacy.inc').read_text()
    assert header.split('namespace desktop_input {\n\n',1)[1].split('} // namespace desktop_input',1)[0]==legacy
    # Frozen published host before Action extraction contains these exact bodies.
    original=(ROOT/'tests/native_action_legacy_host.hpp').read_text()
    assert legacy==original[original.index('inline int mouse_input('):original.index('// SDL/window-owner thread only.')]
    host=(ROOT/'upstream/runtime/host/desktop_input.hpp').read_text()
    assert '#include "sdl_input_events.hpp"' in host
    assert 'inline int mouse_input(' not in host

def test_isolated_sdl_event_parity(tmp_path):
    if not os.environ.get('SDL2_INCLUDE_DIR'):pytest.skip('SDL2_INCLUDE_DIR required')
    for name in ('sdl_input_events.hpp','keymap.hpp'):
        shutil.copyfile(ROOT/'upstream/runtime/host'/name,tmp_path/name)
    exe=tmp_path/'events'
    subprocess.run([*shlex.split(os.environ.get('CXX','g++')),'-std=c++20','-O1','-Wall','-Wextra','-Werror','-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie','-I'+str(tmp_path),'-I'+os.environ['SDL2_INCLUDE_DIR'],str(ROOT/'tests/sdl_input_events.cpp'),os.environ.get('SDL2_LIBRARY','-lSDL2'),'-o',str(exe)],check=True,timeout=45)
    result=subprocess.run([str(exe)],check=True,capture_output=True,text=True,timeout=20,env={**os.environ,'ASAN_OPTIONS':'detect_leaks=0','SDL_VIDEODRIVER':'dummy'})
    assert 'SDL decoder parity 2268 cases' in result.stdout
