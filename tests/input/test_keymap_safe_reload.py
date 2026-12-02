from pathlib import Path
import subprocess

ROOT=Path(__file__).resolve().parents[2]


def test_actual_key_load_preserves_session_on_io_failure(tmp_path):
    host=(ROOT/'upstream/runtime/host/window.cpp').read_text()
    start=host.index('void load_keys()')
    load=host[start:host.index('// when the window gets the focus back',start)]
    start=host.index('void reload_keys_if_changed()');reload=host[start:host.index('#ifdef _WIN32',start)]
    code=r'''
#include "keymap_file.hpp"
#include <cassert>
#include <sys/stat.h>
namespace keymap {
struct Config{int look=1,binding=10;};
enum {Circle,Cross,Triangle,R2};
void parse(const std::string &text,Config &c,std::vector<std::string>&){c.binding=text=="custom keys"?77:10;}
std::string keys_text(const Config &config,int action){
    if(action==R2)return config.binding==77 ? "K" : "M";
    return "Key";
}
Config defaults(){return {};}
std::string default_file_text(){return "default keys";}
}
keymap::Config g_keys;
std::string g_keys_path,g_key_note,kStartNotice;
keymap_file::Snapshot g_keys_disk;bool g_keys_disk_known=false,g_keys_reload_needed=false;
bool g_look_forced=false;int g_look=1,remembered=0,applied=0;
namespace ps2 {void set_video_options(std::uint32_t){}
namespace os {std::filesystem::path path(const std::string &p){return p;}}}
std::filesystem::file_time_type g_keys_time{};
void remember_keys_time(){++remembered;g_keys_time=std::filesystem::last_write_time(g_keys_path);}
void refresh_cursor(){++applied;}
/*LOAD*/
/*RELOAD*/
int main(int argc,char **argv){
    assert(argc==2);g_keys_path=argv[1];
    {std::ofstream file(g_keys_path);file<<"custom keys";}
    load_keys();assert(g_keys.binding==77&&remembered==1&&applied==1);
    assert(g_keys_disk_known&&g_keys_disk.bytes=="custom keys");
    assert(kStartNotice.starts_with("Map [K]"));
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
    assert(kStartNotice.starts_with("Map [M]"));
    assert(remembered==2&&applied==2&&g_key_note.empty());
    const auto stamp=std::filesystem::last_write_time(g_keys_path);
    {std::ofstream out(g_keys_path);out<<"custom keys";}
    std::filesystem::last_write_time(g_keys_path,stamp);g_keys.binding=55;
    reload_keys_if_changed();assert(g_keys.binding==55); // unchanged mtime alone
    g_keys_reload_needed=true;reload_keys_if_changed();
    assert(g_keys.binding==77&&!g_keys_reload_needed&&g_keys_disk.bytes=="custom keys");
    if(::geteuid()!=0){
        assert(::chmod(g_keys_path.c_str(),0000)==0);g_keys_reload_needed=true;
        reload_keys_if_changed();assert(g_keys_reload_needed&&g_keys.binding==77);
        assert(::chmod(g_keys_path.c_str(),0600)==0);reload_keys_if_changed();
        assert(!g_keys_reload_needed&&g_keys.binding==77);
    }
}
'''
    source=tmp_path/'reload.cpp';source.write_text(code.replace('/*LOAD*/',load).replace('/*RELOAD*/',reload));exe=tmp_path/'reload'
    subprocess.run(['g++','-std=c++20','-Wall','-Wextra','-Werror','-fsanitize=undefined',
                    '-fno-sanitize-recover=all','-I'+str(ROOT/'upstream/runtime/host'),'-I'+str(ROOT/'native'),str(source),'-o',str(exe)],check=True)
    subprocess.run([str(exe),str(tmp_path/'keys.ini')],check=True)
