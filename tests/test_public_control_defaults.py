from pathlib import Path
import os
import shlex
import shutil
import subprocess
from unittest import SkipTest

ROOT=Path(__file__).resolve().parents[1]
HOST=ROOT/'upstream/runtime/host'


def test_public_and_debug_controls_share_physical_actions(tmp_path):
    if include := os.environ.get('SDL2_INCLUDE_DIR'):
        flags = ['-I' + include]
        libs = [os.environ.get('SDL2_LIBRARY', '-lSDL2')]
    elif config := shutil.which('sdl2-config'):
        flags = shlex.split(subprocess.check_output([config, '--cflags'], text=True))
        libs = shlex.split(subprocess.check_output([config, '--libs'], text=True))
    else:
        raise SkipTest('SDL2 development headers unavailable (set SDL2_INCLUDE_DIR or install sdl2-config)')
    source=tmp_path/'defaults.cpp'
    source.write_text(r'''
#include "at1_host_input.hpp"
#include "quickmenu.hpp"
#include <cassert>
int main(){
    static_assert(keymap::DpadUp==0&&keymap::Cross==12&&keymap::Circle==13&&keymap::Select==23);
    static_assert(keymap::kChangeableCount==24&&keymap::Help==24&&keymap::Menu==25&&keymap::ActionCount==26);
    const auto expected=keymap::defaults();
    for(bool public_menu:{true,false}) {
        auto config=expected;
        for(int a=0;a<keymap::ActionCount;++a)config.inputs[a]={300+a};
        const auto original=config;
        quickmenu::Menu menu;menu.open(public_menu);menu.set_key_rows(keymap::kChangeableCount);
        menu.move(public_menu?2:7);assert(menu.choose()==quickmenu::Command::change_keys);
        menu.move(23);assert(menu.key_row()==keymap::Select&&menu.choose()==quickmenu::Command::key_edit);
        menu.stop_capture();menu.move(1);
        assert(menu.choose()==quickmenu::Command::none&&menu.choose()==quickmenu::Command::key_defaults);
        std::vector<int> changed;keymap::restore_default_inputs(config,changed);
        assert(changed.size()==24);
        for(int a=0;a<24;++a)assert(config.inputs[a]==expected.inputs[a]&&changed[a]==a);
        assert(config.inputs[keymap::Help]==original.inputs[keymap::Help]);
        assert(config.inputs[keymap::Menu]==original.inputs[keymap::Menu]);
        keymap::restore_default_inputs(config,changed);assert(changed.empty());
        menu.move(1);assert(menu.choose()==quickmenu::Command::key_save);
        menu.move(1);assert(menu.choose()==quickmenu::Command::none&&!menu.on_keys_page());
    }
    // Persisted keys are named. Retired macro names are reported and ignored;
    // they cannot move to Help/Menu or produce L3+R3 after the enum shrinks.
    auto config=expected;std::vector<std::string> problems;
    const std::string file="; custom\nroll = key 350\nrage = key 351\nhelp = H\nmenu = M\ncircle = Q\ncross = J\n";
    keymap::parse(file,config,problems);assert(problems.size()==2);
    assert(problems[0].find("unknown name 'roll'")!=std::string::npos);
    assert(problems[1].find("unknown name 'rage'")!=std::string::npos);
    assert(config.inputs[keymap::Help]==std::vector<int>{SDL_SCANCODE_H});
    assert(config.inputs[keymap::Menu]==std::vector<int>{SDL_SCANCODE_M});
    assert(config.inputs[keymap::Circle]==std::vector<int>{SDL_SCANCODE_Q});
    assert(config.inputs[keymap::Cross]==std::vector<int>{SDL_SCANCODE_J});
    desktop_input::Snapshot retired;retired.set(350);retired.set(351);
    assert(desktop_input::resolve_actions(config,retired).down.none());
    assert(desktop_input::buttons(config,retired)==0);
    std::vector<int> changed;std::string message;
    assert(keymap::assign_input(config,keymap::Square,SDL_SCANCODE_N,changed,message));
    const auto saved=at1_host_input::edited_file_text(file,config,changed);
    auto reloaded=expected;problems.clear();keymap::parse(saved,reloaded,problems);
    assert(problems.size()==2);
    for(int a=0;a<keymap::ActionCount;++a)assert(reloaded.inputs[a]==config.inputs[a]);
    assert(saved.starts_with(file)); // unrelated old/custom lines are retained
    problems.clear();keymap::parse("l3 = V\n",config,problems);assert(problems.empty());
    desktop_input::Snapshot v;v.set(SDL_SCANCODE_V);
    assert(desktop_input::buttons(expected,v)==0&&desktop_input::buttons(config,v)==(1u<<1));

}
''')
    exe=tmp_path/'defaults'
    subprocess.run([*shlex.split(os.environ.get('CXX','g++')),'-std=c++20','-Wall','-Wextra','-Werror','-fsanitize=undefined',
                    '-fno-sanitize-recover=all','-I'+str(HOST),'-I'+str(ROOT/'native'),'-I'+str(ROOT/'upstream/runtime/runtime/include'),*flags,
                    str(source),str(HOST/'keymap.cpp'),str(HOST/'quickmenu.cpp'),*libs,'-o',str(exe)],check=True)
    subprocess.run([str(exe)],check=True)


def test_window_uses_changeable_rows_and_default_inputs():
    window=(HOST/'window.cpp').read_text()
    assert 'g_menu.set_key_rows(keymap::kChangeableCount);' in window
    assert 'keymap::restore_default_inputs(g_keys, changed);' in window
