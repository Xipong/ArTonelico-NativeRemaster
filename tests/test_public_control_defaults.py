from pathlib import Path
import os
import subprocess

ROOT=Path(__file__).resolve().parents[1]


def test_public_defaults_preserve_hidden_compatibility(tmp_path):
    source=tmp_path/'defaults.cpp'
    source.write_text(r'''
#include "at1_host_input.hpp"
#include "quickmenu.hpp"
#include <cassert>
int main(){
    static_assert(at1_host_input::public_action_count==24);
    static_assert(at1_host_input::public_action_count==keymap::Roll);
    auto config=at1_host_input::defaults();
    for(int a=0;a<keymap::ActionCount;++a)config.inputs[a]={300+a};
    const auto original=config,expected=at1_host_input::defaults();
    std::vector<int> changed;
    quickmenu::Menu menu;menu.open(true);menu.move(2);
    assert(menu.choose()==quickmenu::Command::change_keys&&menu.public_controls());
    at1_host_input::restore(config,changed,menu.public_controls()?at1_host_input::public_action_count:keymap::kChangeableCount);
    assert(changed.size()==24);
    for(int a=0;a<24;++a)assert(config.inputs[a]==expected.inputs[a]&&changed[a]==a);
    for(int a=24;a<keymap::ActionCount;++a)assert(config.inputs[a]==original.inputs[a]);
    at1_host_input::restore(config,changed,24);assert(changed.empty());
    assert(menu.back()&&!menu.public_controls());
    menu.open(false);menu.move(7);assert(menu.choose()==quickmenu::Command::change_keys&&!menu.public_controls());
    at1_host_input::restore(config,changed);assert(changed.size()==2);
    assert(config.inputs[keymap::Roll]==expected.inputs[keymap::Roll]);
    assert(config.inputs[keymap::Rage]==expected.inputs[keymap::Rage]);
    assert(config.inputs[keymap::Help]==original.inputs[keymap::Help]);
    assert(config.inputs[keymap::Menu]==original.inputs[keymap::Menu]);
    // Saving only the public changed list leaves custom macro lines intact.
    config=original;at1_host_input::restore(config,changed,24);
    const std::string file="; custom\nroll = key 350\nrage = key 351\nhelp = key 352\n";
    const auto saved=at1_host_input::edited_file_text(file,config,changed);
    assert(saved.find("roll = key 350\nrage = key 351\nhelp = key 352\n")!=std::string::npos);
}
''')
    exe=tmp_path/'defaults'
    include=os.environ.get('SDL2_INCLUDE_DIR','/usr/include/SDL2')
    library=os.environ.get('SDL2_LIBRARY','-lSDL2')
    host=ROOT/'upstream/runtime/host'
    subprocess.run(['g++','-std=c++20','-Wall','-Wextra','-Werror','-fsanitize=undefined',
                    '-fno-sanitize-recover=all','-I'+str(host),'-I'+str(ROOT/'native'),'-I'+str(ROOT/'upstream/runtime/runtime/include'),'-I'+include,
                    str(source),str(host/'keymap.cpp'),str(host/'quickmenu.cpp'),library,'-o',str(exe)],check=True)
    subprocess.run([str(exe)],check=True)
    window=(host/'window.cpp').read_text()
    assert 'count=g_menu.public_controls()?at1_host_input::public_action_count:keymap::kChangeableCount' in window
    assert 'g_menu.set_key_rows(root?at1_host_input::public_action_count:keymap::kChangeableCount);' in window
