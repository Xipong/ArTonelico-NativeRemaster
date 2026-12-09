"""Run settings, input and localization through the SDL window host."""
from pathlib import Path
import os
import shlex
import shutil
import subprocess

import pytest

ROOT = Path(__file__).resolve().parents[2]


@pytest.fixture(scope="module")
def host_binary(tmp_path_factory):
    from sdl_host_build import build, window_sources
    binary = tmp_path_factory.mktemp('window-host') / 'window-host'
    build(binary, ROOT / 'tests/ui/system_settings_host_cpu.cpp', *window_sources(),
          ROOT / 'upstream/runtime/host/quickmenu.cpp', ROOT / 'upstream/runtime/host/stretch.cpp',
          ROOT / 'native/at1_input_prompts.cpp',
          wraps=['SDL_GetTicks', 'SDL_GetTicks64', 'SDL_GetWindowSizeInPixels',
                 'SDL_GetNumAudioDevices', 'SDL_GetAudioDeviceName','SDL_SetWindowSize',
                 'SDL_GetDesktopDisplayMode','SDL_GetCurrentDisplayMode'])
    return binary


@pytest.mark.parametrize('scenario', ['jp', 'ru', 'keymap', 'catalog', 'recovery', 'monitor'])
def test_window_host(host_binary, tmp_path, scenario):
    env = {**os.environ, 'SDL_VIDEODRIVER': 'dummy', 'SDL_AUDIODRIVER': 'dummy'}
    env.pop('PS2_AT1_TEXT_PACKAGE', None)
    if scenario == 'ru':
        env['PS2_AT1_TEXT_PACKAGE'] = 'selected-by-resource-manifest.at1ru'
    subprocess.run([host_binary, tmp_path, scenario], env=env, check=True, timeout=30)


def test_native_preview_countdown_caption(tmp_path):
    """Compile the production caption consumer without requiring the retail ELF."""
    harness = r'''
#include <string>
#include <string_view>
#include <cassert>
#include <iostream>
#include "at1_pc_settings_model.hpp"
using at1::pc_settings::russian_line;
int main() {
    for (int seconds=0;seconds<=15;++seconds) {
        const auto digits=std::to_string(seconds);
        const auto note="Revert in "+digits+" s: keep / cancel";
        assert(note.size()<=30); // original guest line never cuts the deadline
        std::u32string text;
        assert(russian_line(8,note,text));
        assert(text==U"До отмены: "+std::u32string(digits.begin(),digits.end())+U" с. Сохранить?");
        assert(text.size()<=30);
        assert(at1::pc_settings::localized_line(8,note,text,nullptr,true));
        assert(text==U"あと"+std::u32string(digits.begin(),digits.end())+U"秒で元に戻ります");
    }
    std::u32string text;
    assert(russian_line(1,"  Area map: M",text) && text==U"  Карта: M");
    assert(russian_line(2,"> Jump/Back: Left Ctrl",text) && text==U"> Прыжок/назад: Left Ctrl");
    assert(at1::pc_settings::localized_line(1,"  Area map: K",text,nullptr,true) && text==U"  マップ: K");
    assert(russian_line(8,"REVERT FAILED: error",text));
    assert(text==U"REVERT FAILED: error");
    assert(russian_line(8,"Waiting for host...",text));
    assert(text==U"Ожидание ответа...");
    assert(!russian_line(8,"Revert in 16 s: keep / cancel",text));
    assert(!russian_line(8,"Revert in -1 s: keep / cancel",text));
    assert(!russian_line(8,"Revert in  s: keep / cancel",text));
    std::cout<<"PASS native preview countdown captions\n";
}
'''
    cpp=tmp_path/'native-preview-caption.cpp'
    cpp.write_text(harness)
    binary=tmp_path/'native-preview-caption'
    compiler=shlex.split(os.environ.get('CXX') or shutil.which('c++') or '')
    assert compiler, 'C++20 compiler required'
    result=subprocess.run(compiler+['-std=c++20','-Wall','-Wextra','-Werror','-I'+str(ROOT/'native'),str(cpp),'-o',str(binary)],capture_output=True,text=True,timeout=120)
    assert result.returncode==0,result.stdout+result.stderr
    result=subprocess.run([str(binary)],capture_output=True,text=True,timeout=30)
    assert result.returncode==0,result.stdout+result.stderr
    assert 'PASS native preview countdown captions' in result.stdout
