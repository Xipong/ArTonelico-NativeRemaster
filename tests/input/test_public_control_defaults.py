from pathlib import Path
import os
import shlex
import subprocess

from sdl_host_build import sdl_flags

ROOT=Path(__file__).resolve().parents[2]
HOST=ROOT/'upstream/runtime/host'


def test_control_defaults_preserve_physical_actions(tmp_path):
    flags, libs = sdl_flags()
    source=tmp_path/'defaults.cpp'
    source.write_text(r'''
#include "at1_host_input.hpp"
#include <cassert>
int main(){
    const auto expected=keymap::defaults();
    auto fresh=keymap::Config{};
    std::vector<std::string> fresh_problems;
    keymap::parse(keymap::default_file_text(),fresh,fresh_problems);
    assert(fresh_problems.empty());
    for(int a=0;a<keymap::ActionCount;++a)assert(fresh.inputs[a]==expected.inputs[a]);
    // Persisted keys are named. Retired macro names are reported and ignored;
    // they cannot move to Help or produce L3+R3 after the enum shrinks.
    auto config=expected;std::vector<std::string> problems;
    const std::string file="; custom\nroll = key 350\nrage = key 351\nhelp = H\nmenu = M\ncircle = Q\ncross = J\n";
    keymap::parse(file,config,problems);assert(problems.size()==2);
    assert(problems[0].find("unknown name 'roll'")!=std::string::npos);
    assert(problems[1].find("unknown name 'rage'")!=std::string::npos);
    assert(config.inputs[keymap::Help]==std::vector<int>{SDL_SCANCODE_H});
    assert(config.inputs[keymap::Circle]==std::vector<int>{SDL_SCANCODE_Q});
    assert(config.inputs[keymap::Cross]==std::vector<int>{SDL_SCANCODE_J});
    desktop_input::Snapshot retired;retired.set(350);retired.set(351);
    assert(desktop_input::resolve_actions(config,retired).down.none());
    assert(desktop_input::project_source_pad(desktop_input::resolve_actions(config,retired))==0);
    std::vector<int> changed;std::string message;
    assert(keymap::assign_input(config,keymap::Square,SDL_SCANCODE_N,changed,message));
    const auto saved=at1_host_input::edited_file_text(file,config,changed);
    auto reloaded=expected;problems.clear();keymap::parse(saved,reloaded,problems);
    assert(problems.size()==2);
    for(int a=0;a<keymap::ActionCount;++a)assert(reloaded.inputs[a]==config.inputs[a]);
    assert(saved.starts_with(file)); // unrelated old/custom lines are retained
    problems.clear();keymap::parse("l3 = V\n",config,problems);assert(problems.empty());
    desktop_input::Snapshot v;v.set(SDL_SCANCODE_V);
    assert(desktop_input::project_source_pad(desktop_input::resolve_actions(expected,v))==0&&desktop_input::project_source_pad(desktop_input::resolve_actions(config,v))==(1u<<1));

}
''')
    exe=tmp_path/'defaults'
    subprocess.run([*shlex.split(os.environ.get('CXX','g++')),'-std=c++20','-Wall','-Wextra','-Werror','-fsanitize=undefined',
                    '-fno-sanitize-recover=all','-I'+str(HOST),'-I'+str(ROOT/'upstream/runtime/core/host'),'-I'+str(ROOT/'native'),'-I'+str(ROOT/'upstream/runtime/runtime/include'), '-I'+str(ROOT/'upstream/runtime/core/runtime/include'),*flags,
                    str(source),str(HOST/'keymap.cpp'),*libs,'-o',str(exe)],check=True)
    subprocess.run([str(exe)],check=True)
