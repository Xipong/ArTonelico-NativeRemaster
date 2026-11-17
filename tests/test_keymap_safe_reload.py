from pathlib import Path
import subprocess

ROOT=Path(__file__).resolve().parents[1]


def test_actual_key_load_preserves_session_on_io_failure(tmp_path):
    host=(ROOT/'upstream/runtime/host/window.cpp').read_text()
    start=host.index('void load_keys()')
    load=host[start:host.index('// when the window gets the focus back',start)]
    code=r'''
#include "keymap_file.hpp"
#include <cassert>
#include <sys/stat.h>
namespace keymap {
struct Config{int look=1,mouse_stick=0,binding=10;};
enum {Circle,Cross,Triangle};
void parse(const std::string &text,Config &c,std::vector<std::string>&){c.binding=text=="custom keys"?77:10;}
std::string keys_text(const Config&,int){return "Key";}
}
namespace at1_host_input {
keymap::Config defaults(){return {};}
bool upgrade_stock(keymap::Config&){return false;}
std::string default_file_text(){return "default keys";}
}
keymap::Config g_keys;
std::string g_keys_path,g_key_note,kStartNotice;
bool g_look_forced=false;int g_look=1,remembered=0,applied=0;
namespace ps2 {void set_video_options(std::uint32_t){}}
void remember_keys_time(){++remembered;}
void apply_mouse_mode(){++applied;}
/*LOAD*/
int main(int argc,char **argv){
    assert(argc==2);g_keys_path=argv[1];
    {std::ofstream file(g_keys_path);file<<"custom keys";}
    load_keys();assert(g_keys.binding==77&&remembered==1&&applied==1);
    if(::geteuid()!=0){
    assert(::chmod(g_keys_path.c_str(),0000)==0);
    load_keys();assert(::chmod(g_keys_path.c_str(),0600)==0);
    assert(g_keys.binding==77&&remembered==1&&applied==1);
    assert(keymap_file::read(g_keys_path).bytes=="custom keys");
    assert(g_key_note=="Keys reload failed; current bindings kept.");
    }
    std::filesystem::remove(g_keys_path);std::filesystem::create_directory(g_keys_path);
    load_keys();assert(g_keys.binding==77&&std::filesystem::is_directory(g_keys_path));
    std::filesystem::remove(g_keys_path);load_keys();
    assert(g_keys.binding==10&&keymap_file::read(g_keys_path).bytes=="default keys");
    assert(remembered==2&&applied==2&&g_key_note.empty());
}
'''
    source=tmp_path/'reload.cpp';source.write_text(code.replace('/*LOAD*/',load));exe=tmp_path/'reload'
    subprocess.run(['g++','-std=c++20','-Wall','-Wextra','-Werror','-fsanitize=undefined',
                    '-fno-sanitize-recover=all','-I'+str(ROOT/'upstream/runtime/host'),str(source),'-o',str(exe)],check=True)
    subprocess.run([str(exe),str(tmp_path/'keys.ini')],check=True)
