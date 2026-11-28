
import sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

import subprocess
from test_pc_scene_sprite_owner import scope

ROOT=Path(__file__).resolve().parents[2]


def test_stale_baseline_and_explicit_retry(tmp_path):
    host=(ROOT/'upstream/runtime/host/window.cpp').read_text()
    rewrite=scope(host,'bool rewrite_keys_file(const std::function<std::string(const std::string &)> &change, const char *what) {')
    lines=scope(host,'bool write_key_lines(const std::vector<int> &actions) {')
    start=host.index('    case Command::key_save: {')
    save=host[start:host.index('    case Command::key_defaults:',start)]
    save=save.replace('    case Command::key_save: {','void save_displayed(){').replace('        break;','        return;')
    code=r'''
#include "keymap_file.hpp"
#include <cassert>
#include <sys/stat.h>
std::string g_keys_path,g_keys_save_error,g_key_note;int g_keys=99,remembered=0;
keymap_file::Snapshot g_keys_disk;bool g_keys_disk_known=false,g_keys_reload_needed=false;
namespace keymap {constexpr int kChangeableCount=24;
std::string default_file_text(){return "defaults";}}
namespace at1_host_input {
std::string edited_file_text(const std::string&,int current,const std::vector<int>&actions){
    assert(actions.size()==24);return "bindings="+std::to_string(current);
}
}
struct Menu {bool public_controls(){return true;}}g_menu;
void remember_keys_time(){++remembered;}
/*REWRITE*/
/*LINES*/
/*SAVE*/
int main(int argc,char **argv){
    assert(argc==2);g_keys_path=argv[1];
    auto put=[&](const char *text){std::ofstream out(g_keys_path);out<<text;};
    put("custom file");save_displayed();
    assert(g_key_note.find("reload keys.ini before saving")!=std::string::npos);
    assert(keymap_file::read(g_keys_path).bytes=="custom file"&&remembered==0);
    g_keys_disk=keymap_file::read(g_keys_path);g_keys_disk_known=true;
    put("external edit");save_displayed();
    assert(g_key_note.find("keys.ini changed; reopen PC menu to reload")!=std::string::npos);
    assert(keymap_file::read(g_keys_path).bytes=="external edit"&&g_keys==99&&remembered==0&&g_keys_reload_needed);
    std::filesystem::remove(g_keys_path);save_displayed();
    assert(!std::filesystem::exists(g_keys_path)&&remembered==0); // external deletion
    g_keys_disk={};put("new external file");save_displayed();
    assert(keymap_file::read(g_keys_path).bytes=="new external file"); // missing -> new
    g_keys_disk=keymap_file::read(g_keys_path);
    // Temp creation failure preserves baseline and in-memory mappings for retry.
    if(::geteuid()!=0){
        const auto parent=std::filesystem::path(g_keys_path).parent_path();
        assert(::chmod(parent.c_str(),0500)==0);save_displayed();
        assert(::chmod(parent.c_str(),0700)==0);
        assert(g_key_note.find("Not saved:")==0&&remembered==0&&g_keys==99);
        assert(keymap_file::read(g_keys_path).bytes=="new external file");
    }
    save_displayed();
    assert(g_key_note=="Displayed bindings saved."&&remembered==1&&g_keys==99);
    assert(keymap_file::read(g_keys_path).bytes=="bindings=99");
    assert(g_keys_disk.bytes=="bindings=99"&&g_keys_disk.exists);
    g_keys=88;save_displayed();assert(remembered==2&&g_keys_disk.bytes=="bindings=88");
}
'''
    source=tmp_path/'retry.cpp';source.write_text(code.replace('/*REWRITE*/',rewrite).replace('/*LINES*/',lines).replace('/*SAVE*/',save));exe=tmp_path/'retry'
    subprocess.run(['g++','-std=c++20','-Wall','-Wextra','-Werror','-fsanitize=undefined',
                    '-fno-sanitize-recover=all','-I'+str(ROOT/'upstream/runtime/host'),'-I'+str(ROOT/'native'),str(source),'-o',str(exe)],check=True)
    folder=tmp_path/'data';folder.mkdir()
    subprocess.run([str(exe),str(folder/'keys.ini')],check=True)
