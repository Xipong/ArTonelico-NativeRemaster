
import sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

import subprocess
from test_pc_scene_sprite_owner import scope

ROOT=Path(__file__).resolve().parents[2]


def test_actual_host_key_save_and_session_only_feedback(tmp_path):
    host=(ROOT/'upstream/runtime/host/window.cpp').read_text()
    rewrite=scope(host,'bool rewrite_keys_file(const std::function<std::string(const std::string &)> &change, const char *what) {')
    lines=scope(host,'bool write_key_lines(const std::vector<int> &actions) {')
    start=host.index('        g_menu.stop_capture();\n        g_key_note = message;')
    feedback=host[start:host.index('\n    }\n    menu_paint();',start)]
    code=r'''
#include "keymap_file.hpp"
#include <cassert>
#include <cstdio>
std::string g_keys_path,g_key_note,g_keys_save_error;int g_keys=0,remembered=0;
keymap_file::Snapshot g_keys_disk;bool g_keys_disk_known=true,g_keys_reload_needed=false;
void remember_keys_time(){++remembered;}
namespace keymap {std::string default_file_text(){return "default keys\n";}}
namespace at1_host_input {
std::string edited_file_text(const std::string &text,int,const std::vector<int>&){return text+"edited\n";}
}
struct Menu {bool capture=true;void stop_capture(){capture=false;}} g_menu;
/*REWRITE*/
/*LINES*/
void accepted_binding(){std::vector<int> changed{1};std::string message="Binding updated.";
/*FEEDBACK*/
}
int main(int argc,char **argv){
    assert(argc==2);g_keys_path=argv[1];
    accepted_binding();assert(!g_menu.capture&&remembered==1);
    assert(g_key_note=="Binding updated.");
    assert(keymap_file::read(g_keys_path).bytes=="default keys\nedited\n");
    // Directory rejection is a save failure, not a falsely successful update.
    std::filesystem::remove(g_keys_path);std::filesystem::create_directory(g_keys_path);
    accepted_binding();assert(remembered==1);
    assert(g_key_note=="Not saved: session only. Binding updated.");
    assert(std::filesystem::is_directory(g_keys_path));
    g_keys_path.clear();accepted_binding();assert(remembered==1);
    assert(g_key_note.find("Not saved: session only.")==0);
    assert(write_key_lines({})); // no change never rewrites or reports a save
}
'''
    code=code.replace('/*REWRITE*/',rewrite).replace('/*LINES*/',lines).replace('/*FEEDBACK*/',feedback)
    source=tmp_path/'host.cpp';source.write_text(code);exe=tmp_path/'host'
    subprocess.run(['g++','-std=c++20','-Wall','-Wextra','-Werror','-fsanitize=undefined',
                    '-fno-sanitize-recover=all','-I'+str(ROOT/'upstream/runtime/host'),'-I'+str(ROOT/'native'),str(source),'-o',str(exe)],check=True)
    subprocess.run([str(exe),str(tmp_path/'keys.ini')],check=True)
    assert 'const bool saved=write_key_lines(changed);' in host
    assert 'if(!saved)g_key_note="Not saved: session only. "+g_key_note;' in host
