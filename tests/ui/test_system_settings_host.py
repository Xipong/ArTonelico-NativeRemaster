"""Run settings, input and localization through the SDL window host."""
from pathlib import Path
import os
import shlex
import shutil
import subprocess

import pytest

ROOT = Path(__file__).resolve().parents[2]


def test_windowed_preview_restore_size(tmp_path):
    """Transient client sizes at Begin must not poison the rollback target."""
    from native_fixture_build import NativeProgram, run_native
    from sdl_host_build import source_function
    source = (ROOT / 'upstream/runtime/host/window/settings.cpp').read_text(encoding='utf-8')
    (tmp_path / 'edit_player_setting.inc').write_text(source_function(source, 'bool edit_player_setting('))
    program = NativeProgram(('tests/ui/windowed_preview_cpu.cpp',),
                            includes=(tmp_path, 'native', 'upstream/runtime/host',
                                      'upstream/runtime/runtime/include'), sdl=True)
    run_native(program.build(tmp_path / 'windowed-preview'), tmp_path)


@pytest.fixture(scope="module")
def host_binary(tmp_path_factory):
    from sdl_host_build import build, window_sources
    binary = tmp_path_factory.mktemp('window-host') / 'window-host'
    build(binary, ROOT / 'tests/ui/system_settings_host_cpu.cpp', *window_sources(),
          ROOT / 'upstream/runtime/host/quickmenu.cpp', ROOT / 'upstream/runtime/core/host/stretch.cpp',
          ROOT / 'native/at1_input_prompts.cpp',
          wraps=['SDL_ShowSimpleMessageBox','SDL_GetTicks', 'SDL_GetTicks64', 'SDL_GetWindowSizeInPixels',
                 'SDL_GetNumAudioDevices', 'SDL_GetAudioDeviceName','SDL_SetWindowSize',
                 'SDL_GetDesktopDisplayMode','SDL_GetCurrentDisplayMode'])
    return binary


@pytest.mark.parametrize('scenario', ['jp', 'ru', 'keymap', 'quit', 'catalog', 'recovery', 'monitor',
                                      'wide-quick', 'selected-jp', 'selected-ru'])
def test_window_host(host_binary, tmp_path, scenario):
    env = {**os.environ, 'SDL_VIDEODRIVER': 'dummy', 'SDL_AUDIODRIVER': 'dummy'}
    env.pop('PS2_AT1_TEXT_PACKAGE', None)
    env.pop('PS2_PLAYER_LANGUAGE', None)
    if scenario in ('ru', 'selected-jp', 'keymap'):
        env['PS2_AT1_TEXT_PACKAGE'] = 'selected-by-resource-manifest.at1ru'
    if scenario in ('selected-jp', 'selected-ru'):
        env['PS2_PLAYER_LANGUAGE'] = 'japanese' if scenario == 'selected-jp' else 'ru-opening'
        env['PS2_PLAYER_MANIFEST_OWNS_PACKS'] = '1'
    if scenario == 'catalog':
        # A regular, valid catalog behind a link must not be loaded. Windows
        # without symlink privileges can exercise the same guard via a junction.
        target = tmp_path / 'original'
        target.mkdir()
        linked = tmp_path / 'linked'
        linked.mkdir()
        try:
            (linked / 'pc-settings.lang').symlink_to(target / 'pc-settings.lang')
        except OSError as error:
            if getattr(error, 'winerror', None) != 1314:
                raise
            import _winapi
            linked.rmdir()
            _winapi.CreateJunction(str(target), str(linked))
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
    namespace pc=at1::pc_settings;
    using Code=at1::settings::StatusCode;
    pc::View view;view.preview=true;view.note=Code::preview;
    for (int seconds=0;seconds<=15;++seconds) {
        view.preview_seconds=seconds;
        const auto page=pc::build(view,0);
        const auto digits=std::to_string(seconds);
        assert(page.note==U"До отмены: "+std::u32string(digits.begin(),digits.end())+U" с. Сохранить?");
        assert(page.note.size()<=30);
        std::u32string text;
        assert(russian_line(8,page,text));
        assert(text==U"До отмены: "+std::u32string(digits.begin(),digits.end())+U" с. Сохранить?");
        assert(text.size()<=30);
        assert(pc::localized_line(8,page,text,nullptr,true));
        assert(text==U"あと"+std::u32string(digits.begin(),digits.end())+U"秒で元に戻ります");
    }
    std::u32string text;
    view={};view.section=pc::Section::controls;
    view.key_rows[0].action=19;view.key_rows[1].action=12;
    std::snprintf(view.key_rows[0].keys.data(),view.key_rows[0].keys.size(),"M");
    std::snprintf(view.key_rows[1].keys.data(),view.key_rows[1].keys.size(),"Left Ctrl");
    assert(russian_line(1,pc::build(view,1),text) && text==U"  Карта: M");
    assert(russian_line(2,pc::build(view,1),text) && text==U"> Прыжок/назад: Left Ctrl");
    std::snprintf(view.key_rows[0].keys.data(),view.key_rows[0].keys.size(),"K");
    assert(pc::localized_line(1,pc::build(view,1),text,nullptr,true) && text==U"  マップ: K");
    view.note={Code::diagnostic,"REVERT FAILED: error"};
    assert(russian_line(8,pc::build(view,0),text) && text==U"REVERT FAILED: error");
    assert(russian_line(8,pc::build(view,0,true),text) && text==U"Ожидание ответа...");
    // Countdown-looking diagnostics stay opaque; no English text is a command.
    view.note={Code::diagnostic,"Revert in 16 s: keep / cancel"};
    assert(russian_line(8,pc::build(view,0),text) && text==U"Revert in 16 s: keep / cancel");
    std::cout<<"PASS native preview countdown captions\n";
}
'''
    cpp=tmp_path/'native-preview-caption.cpp'
    cpp.write_text(harness)
    binary=tmp_path/'native-preview-caption'
    compiler=shlex.split(os.environ.get('CXX') or shutil.which('c++') or '')
    assert compiler, 'C++20 compiler required'
    result=subprocess.run(compiler+['-std=c++20','-Wall','-Wextra','-Werror','-I'+str(ROOT/'native'),
                    '-I'+str(ROOT/'upstream/runtime/core/runtime/include'),str(cpp),'-o',str(binary)],capture_output=True,text=True,timeout=120)
    assert result.returncode==0,result.stdout+result.stderr
    result=subprocess.run([str(binary)],capture_output=True,text=True,timeout=30)
    assert result.returncode==0,result.stdout+result.stderr
    assert 'PASS native preview countdown captions' in result.stdout
