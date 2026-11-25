"""Exact production host bridge; mock SDL/transport, real settings persistence."""
from pathlib import Path
import os
import shlex
import shutil
import subprocess

ROOT = Path(__file__).resolve().parents[1]


def test_original_system_page_host_transaction(tmp_path):
    source = (ROOT / 'upstream/runtime/host/window.cpp').read_text()
    begin = source.index('bool edit_player_setting(')
    end = source.index('void toggle_fullscreen()', begin)
    # The text-catalog loader has its own real-consumer test; keep this fixture
    # scoped to the transaction and the page bridge.
    catalog = source.index('void load_pc_settings_text(', begin)
    bridge = source.index('bool g_system_settings = ', catalog)
    audio = source.index('bool enumerate_audio_choices(')
    audio_end = source.index('// once per video frame (from pace)', audio)
    # Native binding capture/file writes are outside this settings transaction
    # fixture. Keep those boundaries unreachable; use real audio owners below.
    boundaries = r'''
#include "keymap.hpp"
bool g_system_controls=false,g_controls_wait_release=false;
unsigned g_controls_page=0;int g_controls_capture=-1;std::string g_controls_note;
keymap::Config g_keys{};
namespace keymap {std::string keys_text(const Config&,int){std::abort();}}
struct ControlsDesktopBoundary {void suppress(){std::abort();}}g_desktop;
struct ControlsPortBoundary {void suspend(){std::abort();}}g_port_gate[2];
bool write_key_lines(const std::vector<int>&){std::abort();}
'''
    (tmp_path / 'system-settings-owner.inc').write_text(
        boundaries + source[audio:audio_end] + source[begin:catalog] + source[bridge:end])
    binary = tmp_path / 'system-settings-host'
    compiler = shlex.split(os.environ.get('CXX') or shutil.which('c++') or '')
    assert compiler, 'C++20 compiler required'
    result = subprocess.run(compiler + ['-std=c++20', '-Wall', '-Wextra', '-Werror',
        '-I' + str(tmp_path), '-I' + str(ROOT / 'native'),
        '-I' + str(ROOT / 'upstream/runtime/host'),
        '-I' + str(ROOT / 'upstream/runtime/runtime/include'),
        str(ROOT / 'tests/system_settings_host_cpu.cpp'), '-o', str(binary)],
        capture_output=True, text=True, timeout=120)
    assert result.returncode == 0, result.stdout + result.stderr
    for locale in ('jp', 'ru'):
        data = tmp_path / locale
        data.mkdir()
        env = dict(os.environ)
        env.pop('PS2_AT1_TEXT_PACKAGE', None)
        if locale == 'ru':
            env['PS2_AT1_TEXT_PACKAGE'] = 'selected-by-resource-manifest.at1ru'
        result = subprocess.run([str(binary), str(data), locale], env=env,
                                capture_output=True, text=True, timeout=30)
        assert result.returncode == 0, result.stdout + result.stderr
        assert 'PASS actual host bridge' in result.stdout


def test_system_bridge_runs_on_host_and_all_load_inputs_invalidate_transaction():
    source = (ROOT / 'upstream/runtime/host/window.cpp').read_text()
    poll = source.split('void poll() {', 1)[1].split('void show_pixels(', 1)[0]
    assert 'service_system_settings();' in poll
    assert source.count('ps2::quick_request(') == 1
    assert 'if (key == ps2::QuickKey::load && !reset_system_settings()) return;' in source
    assert 'if (!reset_system_settings()) return;' in source.split('void open_menu(', 1)[1].split('void close_menu(', 1)[0]
    command = source.split('void menu_command(', 1)[1].split('bool is_help_key(', 1)[0]
    assert 'edit_player_setting' not in command
    assert 'accepted=edit_player_setting(request.command, request.step);' in source
    assert 'g_settings.draft.fps=' not in command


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
    assert (ROOT/'native/at1_system_menu.cpp').read_bytes()==(ROOT/'upstream/runtime/runtime/src/at1_system_menu.cpp').read_bytes()
